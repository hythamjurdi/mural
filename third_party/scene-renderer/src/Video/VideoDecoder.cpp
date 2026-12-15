#include "VideoDecoder.hpp"

#include "Fs/IBinaryStream.h"
#include "Utils/Logging.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vulkan.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <mutex>
#include <thread>

#include <unistd.h>

// Mural: decoding on a device of the decoder's own needs the queue list of the device context
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(59, 34, 100)
#    define MURAL_ISOLATED_VIDEO 1
#else
#    define MURAL_ISOLATED_VIDEO 0
#endif

using namespace wallpaper;
using namespace wallpaper::video;

namespace
{

std::string AvError(int code) {
    char buf[AV_ERROR_MAX_STRING_SIZE] {};
    av_strerror(code, buf, sizeof(buf));
    return buf;
}

// AVIO view of [base, base + size) of a VFS stream. Only the decoder thread
// touches it after Open().
struct SliceIo {
    std::shared_ptr<fs::IBinaryStream> stream;
    i64                                base { 0 };
    i64                                size { 0 };
    i64                                pos { 0 };

    static int Read(void* opaque, uint8_t* buf, int buf_size) {
        auto*     io   = static_cast<SliceIo*>(opaque);
        const i64 left = io->size - io->pos;
        if (left <= 0) return AVERROR_EOF;
        const i64 want = std::min<i64>(buf_size, left);
        if (! io->stream->SeekSet((idx)(io->base + io->pos))) return AVERROR(EIO);
        const usize got = io->stream->Read(buf, (usize)want);
        if (got == 0) return AVERROR_EOF;
        io->pos += (i64)got;
        return (int)got;
    }

    static int64_t Seek(void* opaque, int64_t offset, int whence) {
        auto* io = static_cast<SliceIo*>(opaque);
        if (whence & AVSEEK_SIZE) return io->size;
        i64 next = 0;
        switch (whence & ~AVSEEK_FORCE) {
        case SEEK_SET: next = offset; break;
        case SEEK_CUR: next = io->pos + offset; break;
        case SEEK_END: next = io->size + offset; break;
        default: return AVERROR(EINVAL);
        }
        if (next < 0 || next > io->size) return AVERROR(EINVAL);
        io->pos = next;
        return next;
    }
};

enum class SlotState
{
    Free,  // may be written by the worker
    Ready, // holds a decoded frame not yet displayed
    Shown, // returned by Acquire(); must not be written
};

// Never skip more than this many frames in a row while catching up, so a
// decoder slower than real time still shows (late) frames instead of none.
constexpr int kMaxSkipRun = 12;
// Frames this far behind the clock are decoded but not converted.
constexpr double kSkipBehind = 0.25;

} // namespace

// Mural: picks the GPU output of the attached device (Vulkan Video or VA-API) when the decoder
// offers it, else the first software one.
enum AVPixelFormat PickFormat(AVCodecContext* ctx, const enum AVPixelFormat* fmts) {
    AVPixelFormat want = AV_PIX_FMT_VULKAN;
    if (ctx && ctx->hw_device_ctx &&
        reinterpret_cast<AVHWDeviceContext*>(ctx->hw_device_ctx->data)->type == AV_HWDEVICE_TYPE_VAAPI)
        want = AV_PIX_FMT_VAAPI;
    for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; p++)
        if (*p == want) return *p;
    for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; p++) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
        if (d && ! (d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return fmts[0];
}

void NoFree(void*, uint8_t*) {}

// Mural: video wallpapers (mural-scene --video) insist on the GPU decoder they asked for; video
// textures inside scenes may fall back to software.
bool StrictHardware() {
    return std::getenv("MURAL_VIDEO_EXIT_ON_FAIL") != nullptr &&
           std::getenv("MURAL_VIDEO_INTEROP_TEST") == nullptr;
}

// Mural: decoder threads for software decoding: a few for a wallpaper layer, more for
// pictures beyond 4K (a 5K H.264 video needs several cores to keep up).
int SoftwareThreads(int w, int h) {
    const unsigned hc = std::max(1u, std::thread::hardware_concurrency());
    if ((long)w * h > 3840L * 2160L) return (int)std::clamp(hc / 4, 2u, 6u);
    return (int)std::clamp(hc / 4, 1u, 4u);
}

// Mural: GPU video decoders (NVIDIA, AMD, Intel alike) take H.264 up to 4096 pixels per side and
// the newer codecs up to 8192; larger videos go straight to software decoding.
bool BeyondGpuDecoders(const AVCodecParameters* cp) {
    const int limit = cp->codec_id == AV_CODEC_ID_H264 || cp->codec_id == AV_CODEC_ID_MPEG2VIDEO ? 4096 : 8192;
    return cp->width > limit || cp->height > limit;
}

// Mural: does this codec decode on `type` through a device context?
bool CodecHasHw(const AVCodec* codec, AVHWDeviceType type) {
    for (int i = 0;; i++) {
        const AVCodecHWConfig* c = avcodec_get_hw_config(codec, i);
        if (! c) return false;
        if (c->device_type == type && (c->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) return true;
    }
}

// Mural: a Vulkan device of FFmpeg's own, kept only if it has a video decode queue (AMD/Intel
// drivers without Vulkan Video would otherwise end in software decoding).
bool CreateVulkanVideoDevice(AVBufferRef** out) {
    if (av_hwdevice_ctx_create(out, AV_HWDEVICE_TYPE_VULKAN, nullptr, nullptr, 0) < 0) return false;
    bool decode = false;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(59, 34, 100)
    const auto* hw = static_cast<const AVVulkanDeviceContext*>(
        reinterpret_cast<AVHWDeviceContext*>((*out)->data)->hwctx);
    for (int i = 0; i < hw->nb_qf; i++)
        if (hw->qf[i].flags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) decode = true;
#else
    decode = true; // older FFmpeg: let the decoder find out
#endif
    if (! decode) av_buffer_unref(out);
    return decode;
}


#if MURAL_ISOLATED_VIDEO
// Mural: an FFmpeg Vulkan device of the decoder's own (Options::isolated) plus what copies decoded
// frames into the renderer's shared buffers: functions, one queue, a command buffer and a fence,
// and the imported buffers.
struct IsoDevice {
    AVBufferRef*    ref { nullptr }; // not owned here
    VkDevice        dev { VK_NULL_HANDLE };
    VkQueue         queue { VK_NULL_HANDLE };
    uint32_t        family { 0 };
    VkCommandPool   pool { VK_NULL_HANDLE };
    VkCommandBuffer cb { VK_NULL_HANDLE };
    VkFence         fence { VK_NULL_HANDLE };
    std::vector<VkBuffer>       bufs;
    std::vector<VkDeviceMemory> mems;

#    define MURAL_ISO_FNS(X)                                                                     \
        X(vkGetDeviceQueue) X(vkCreateCommandPool) X(vkDestroyCommandPool)                     \
        X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)              \
        X(vkCmdPipelineBarrier) X(vkCmdCopyImageToBuffer) X(vkQueueSubmit) X(vkQueueWaitIdle)  \
        X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences)                 \
        X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements)                  \
        X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory)
#    define MURAL_ISO_DECL(n) PFN_##n n {};
    MURAL_ISO_FNS(MURAL_ISO_DECL)
#    undef MURAL_ISO_DECL

    // Loads the functions, takes a queue and imports `shared`. False leaves it for Free().
    bool Init(AVBufferRef* device, const std::vector<VideoDecoder::SharedBuffer>& shared,
              u64 bytes) {
        ref       = device;
        auto* hw  = static_cast<AVVulkanDeviceContext*>(
            reinterpret_cast<AVHWDeviceContext*>(device->data)->hwctx);
        dev       = hw->act_dev;
        auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
            hw->get_proc_addr(hw->inst, "vkGetDeviceProcAddr"));
        if (! gdpa) return false;
        bool all = true;
#    define MURAL_ISO_LOAD(n)                                                           \
        n = reinterpret_cast<PFN_##n>(gdpa(dev, #n));                                   \
        if (! n) {                                                                      \
            LOG_ERROR("video: decode device lacks %s", #n);                             \
            all = false;                                                                \
        }
        MURAL_ISO_FNS(MURAL_ISO_LOAD)
#    undef MURAL_ISO_LOAD
        if (! all) return false;
        // a queue that can copy: graphics, compute or transfer
        int pick = -1;
        for (int i = 0; i < hw->nb_qf && pick < 0; i++)
            if (hw->qf[i].flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT))
                pick = i;
        if (pick < 0) return false;
        family = (uint32_t)hw->qf[pick].idx;
        vkGetDeviceQueue(dev, family, 0, &queue);

        const VkCommandPoolCreateInfo pci { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                            .queueFamilyIndex = family };
        if (vkCreateCommandPool(dev, &pci, nullptr, &pool) != VK_SUCCESS) return false;
        const VkCommandBufferAllocateInfo ai { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                               .commandPool        = pool,
                                               .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                               .commandBufferCount = 1 };
        if (vkAllocateCommandBuffers(dev, &ai, &cb) != VK_SUCCESS) return false;
        const VkFenceCreateInfo fci { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        if (vkCreateFence(dev, &fci, nullptr, &fence) != VK_SUCCESS) return false;

        for (const auto& sb : shared) {
            const VkExternalMemoryBufferCreateInfo ext {
                .sType       = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
            const VkBufferCreateInfo bci { .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                           .pNext       = &ext,
                                           .size        = bytes,
                                           .usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                           .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
            VkBuffer b = VK_NULL_HANDLE;
            if (vkCreateBuffer(dev, &bci, nullptr, &b) != VK_SUCCESS) return false;
            bufs.push_back(b);
            const int fd = dup(sb.fd);
            if (fd < 0) return false;
            const VkMemoryDedicatedAllocateInfo ded { .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                                                      .buffer = b };
            const VkImportMemoryFdInfoKHR imp { .sType      = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
                                                .pNext      = &ded,
                                                .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                                                .fd         = fd };
            const VkMemoryAllocateInfo mai { .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                             .pNext           = &imp,
                                             .allocationSize  = sb.alloc_size,
                                             .memoryTypeIndex = sb.memory_type };
            VkDeviceMemory mem = VK_NULL_HANDLE;
            if (const VkResult r = vkAllocateMemory(dev, &mai, nullptr, &mem); r != VK_SUCCESS) {
                close(fd); // the import takes the fd only when it succeeds
                LOG_ERROR("video: cannot import the shared frame memory (%d)", (int)r);
                return false;
            }
            mems.push_back(mem);
            if (vkBindBufferMemory(dev, b, mem, 0) != VK_SUCCESS) return false;
        }
        return true;
    }

    void Free() {
        if (dev == VK_NULL_HANDLE) return;
        if (queue && vkQueueWaitIdle) vkQueueWaitIdle(queue);
        for (VkBuffer b : bufs) vkDestroyBuffer(dev, b, nullptr);
        for (VkDeviceMemory m : mems) vkFreeMemory(dev, m, nullptr);
        if (fence) vkDestroyFence(dev, fence, nullptr);
        if (pool) vkDestroyCommandPool(dev, pool, nullptr);
        *this = IsoDevice {};
    }

    // Copies the NV12 Vulkan frame `f` (on this device) into shared buffer `slot`: luma rows,
    // then chroma rows, `stride` bytes each; waits until it is done.
    bool Copy(AVFrame* f, int slot, u32 w, u32 h, u32 stride) {
        auto* hwfc = reinterpret_cast<AVHWFramesContext*>(f->hw_frames_ctx->data);
        auto* vkfc = static_cast<AVVulkanFramesContext*>(hwfc->hwctx);
        auto* vkf  = reinterpret_cast<AVVkFrame*>(f->data[0]);
        const VkBuffer buf = bufs[(usize)slot];
        const u32  cw = (w + 1) / 2, ch = (h + 1) / 2;
        const bool multiplane = vkf->img[1] == VK_NULL_HANDLE;
        const u32  nimg       = multiplane ? 1u : 2u;

        const VkCommandBufferBeginInfo bi { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
        vkfc->lock_frame(hwfc, vkf);
        std::array<VkImageMemoryBarrier, 2> pre {};
        for (u32 k = 0; k < nimg; k++)
            pre[k] = VkImageMemoryBarrier { .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                            .srcAccessMask       = VK_ACCESS_MEMORY_WRITE_BIT,
                                            .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
                                            .oldLayout           = vkf->layout[k],
                                            .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                            .image               = vkf->img[k],
                                            .subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, nimg, pre.data());
        const VkBufferImageCopy luma {
            .bufferOffset      = 0,
            .bufferRowLength   = stride,
            .bufferImageHeight = 0,
            .imageSubresource  = { multiplane ? (VkImageAspectFlags)VK_IMAGE_ASPECT_PLANE_0_BIT
                                              : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageOffset       = { 0, 0, 0 },
            .imageExtent       = { w, h, 1 } };
        vkCmdCopyImageToBuffer(cb, vkf->img[0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &luma);
        const VkBufferImageCopy chroma {
            .bufferOffset      = (VkDeviceSize)stride * h,
            .bufferRowLength   = stride / 2, // two-byte texels
            .bufferImageHeight = 0,
            .imageSubresource  = { multiplane ? (VkImageAspectFlags)VK_IMAGE_ASPECT_PLANE_1_BIT
                                              : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageOffset       = { 0, 0, 0 },
            .imageExtent       = { cw, ch, 1 } };
        vkCmdCopyImageToBuffer(cb, vkf->img[multiplane ? 0 : 1], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               buf, 1, &chroma);
        // hand the buffer over to the renderer's device
        const VkBufferMemoryBarrier rel { .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                          .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                                          .dstAccessMask       = 0,
                                          .srcQueueFamilyIndex = family,
                                          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
                                          .buffer              = buf,
                                          .offset              = 0,
                                          .size                = VK_WHOLE_SIZE };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                             0, nullptr, 1, &rel, 0, nullptr);
        if (vkEndCommandBuffer(cb) != VK_SUCCESS) {
            vkfc->unlock_frame(hwfc, vkf);
            return false;
        }
        std::array<VkSemaphore, 2>          sems {};
        std::array<uint64_t, 2>             wait_vals {}, sig_vals {};
        std::array<VkPipelineStageFlags, 2> stages {};
        for (u32 k = 0; k < nimg; k++) {
            sems[k]      = vkf->sem[k];
            wait_vals[k] = vkf->sem_value[k];
            sig_vals[k]  = vkf->sem_value[k] + 1;
            stages[k]    = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        }
        const VkTimelineSemaphoreSubmitInfo tl { .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                                                 .waitSemaphoreValueCount   = nimg,
                                                 .pWaitSemaphoreValues      = wait_vals.data(),
                                                 .signalSemaphoreValueCount = nimg,
                                                 .pSignalSemaphoreValues    = sig_vals.data() };
        const VkSubmitInfo si { .sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                .pNext                = &tl,
                                .waitSemaphoreCount   = nimg,
                                .pWaitSemaphores      = sems.data(),
                                .pWaitDstStageMask    = stages.data(),
                                .commandBufferCount   = 1,
                                .pCommandBuffers      = &cb,
                                .signalSemaphoreCount = nimg,
                                .pSignalSemaphores    = sems.data() };
        const VkResult res = vkQueueSubmit(queue, 1, &si, fence);
        if (res == VK_SUCCESS)
            for (u32 k = 0; k < nimg; k++) {
                vkf->layout[k] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                vkf->access[k] = (VkAccessFlagBits2)VK_ACCESS_2_TRANSFER_READ_BIT;
                vkf->sem_value[k]++;
            }
        vkfc->unlock_frame(hwfc, vkf);
        if (res != VK_SUCCESS) return false;
        const bool done = vkWaitForFences(dev, 1, &fence, VK_TRUE, 2'000'000'000ull) == VK_SUCCESS;
        vkResetFences(dev, 1, &fence);
        return done;
    }
};

// Mural: FFmpeg's own Vulkan device on the GPU with this UUID, kept when it can decode video
// (or for tests, MURAL_VIDEO_INTEROP_TEST) and share memory through fds.
bool CreateIsoDevice(const VideoDecoder::Options& opts, AVBufferRef** out) {
    const auto& uuid = opts.device_uuid;
    *out             = opts.make_device ? static_cast<AVBufferRef*>(opts.make_device()) : nullptr;
    if (*out) { // made with exactly what decoding needs
        static bool said = false;
        if (! said) LOG_INFO("video: lean decode device (one decode queue, one copy queue)");
        said = true;
        return true;
    }
    char s[40];
    std::snprintf(s, sizeof(s),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7], uuid[8],
                  uuid[9], uuid[10], uuid[11], uuid[12], uuid[13], uuid[14], uuid[15]);
    if (const int r = av_hwdevice_ctx_create(out, AV_HWDEVICE_TYPE_VULKAN, s, nullptr, 0); r < 0) {
        LOG_INFO("video: no decode device of its own (%s)", AvError(r).c_str());
        return false;
    }
    const auto* hw = static_cast<const AVVulkanDeviceContext*>(
        reinterpret_cast<AVHWDeviceContext*>((*out)->data)->hwctx);
    bool decode = std::getenv("MURAL_VIDEO_INTEROP_TEST") != nullptr, fd = false;
    for (int i = 0; i < hw->nb_qf; i++)
        if (hw->qf[i].flags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) decode = true;
    for (int i = 0; i < hw->nb_enabled_dev_extensions; i++)
        if (! std::strcmp(hw->enabled_dev_extensions[i], VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME)) fd = true;
    if (! decode || ! fd) {
        LOG_INFO("video: the decode device of its own lacks %s", ! decode ? "a video decode queue"
                                                                           : "memory sharing");
        av_buffer_unref(out);
        return false;
    }
    return true;
}
#endif

struct VideoDecoder::Impl {
    VideoDecoder::Options opts;
    AVBufferRef*          hw_dev { nullptr };
    // Mural: GPU-frame mode (Options::shared_device)
    AVBufferRef*          gpu_dev { nullptr };   // the renderer's device
    AVBufferRef*          upload_fc { nullptr }; // NV12 frames for software-decoded pictures
    AVFrame*              nv12 { nullptr };      // software NV12 picture before upload
    std::vector<AVFrame*> gpu_slots;
    bool                  gpu_decoded { false };
#if MURAL_ISOLATED_VIDEO
    // Mural: Options::isolated
    bool                                      iso_mode { false };
    IsoDevice                                 iso;
    std::vector<VideoDecoder::SharedBuffer>   shared;
    AVFrame*                                  iso_frame { nullptr };
    std::chrono::steady_clock::time_point     iso_since {};
    std::thread                               reaper; // releases a replaced device
    bool                                      iso_logged { false };
#endif
    const char*           hw_name { nullptr }; // GPU decoder attached ("Vulkan Video", "VA-API")
    bool                  first_checked { false };
    AVFrame*              sw { nullptr }; // GPU frames downloaded here when not NV12
    i32                   slot_w { 0 };
    i32                   slot_h { 0 };
    bool                  bt709 { true };
    bool                  full_range { false };
    double                fps { 30.0 };
    SliceIo          io;
    AVIOContext*     avio { nullptr };
    AVFormatContext* fmt { nullptr };
    AVCodecContext*  codec { nullptr };
    SwsContext*      sws { nullptr };
    AVPacket*        pkt { nullptr };
    AVFrame*         frame { nullptr };
    int              stream_index { -1 };
    AVRational       time_base { 1, 1 };
    i64              start_ts { 0 };
    double           nominal_frame { 1.0 / 30.0 };
    i32              width { 0 };
    i32              height { 0 };

    // worker state
    std::thread                worker;
    mutable std::mutex         mtx;
    std::condition_variable    cv;
    bool                       stop { false };
    std::vector<std::uint8_t*> slot_ptrs;
    std::vector<SlotState>     slot_state;
    std::vector<double>        slot_time;
    int                        shown { -1 };
    double                     target { 0.0 };
    std::atomic<double>        loop_length { 0.0 };
    std::atomic<bool>          failed { false };

    ~Impl() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            stop = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
#if MURAL_ISOLATED_VIDEO
        iso.Free();
        av_frame_free(&iso_frame);
        if (reaper.joinable()) reaper.join();
        for (auto& sb : shared)
            if (sb.fd >= 0) close(sb.fd);
#endif
        for (auto*& f : gpu_slots) av_frame_free(&f);
        av_frame_free(&nv12);
        av_buffer_unref(&upload_fc);
        sws_freeContext(sws);
        av_frame_free(&sw);
        av_frame_free(&frame);
        av_packet_free(&pkt);
        avcodec_free_context(&codec);
        avformat_close_input(&fmt);
        if (avio) av_freep(&avio->buffer);
        avio_context_free(&avio);
        av_buffer_unref(&hw_dev);
        av_buffer_unref(&gpu_dev);
    }

    // Next decoded frame into `frame`. Loops to the start at end of stream.
    // Returns false on an unrecoverable error.
    bool decodeNext(bool& looped) {
        looped = false;
        for (int attempts = 0; attempts < 2; attempts++) {
            while (true) {
                int r = avcodec_receive_frame(codec, frame);
                if (r == 0) return true;
                if (r == AVERROR_EOF) break;
                if (r != AVERROR(EAGAIN)) {
                    LOG_ERROR("video texture: decode failed: %s", AvError(r).c_str());
                    return false;
                }
                r = av_read_frame(fmt, pkt);
                if (r == AVERROR_EOF) {
                    avcodec_send_packet(codec, nullptr); // drain
                    continue;
                }
                if (r < 0) {
                    LOG_ERROR("video texture: read failed: %s", AvError(r).c_str());
                    return false;
                }
                if (pkt->stream_index == stream_index) {
                    r = avcodec_send_packet(codec, pkt);
                    if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_INVALIDDATA) {
                        av_packet_unref(pkt);
                        LOG_ERROR("video texture: send packet failed: %s", AvError(r).c_str());
                        return false;
                    }
                }
                av_packet_unref(pkt);
            }
            // End of stream: rewind and loop.
            looped = true;
            if (avformat_seek_file(fmt, stream_index, INT64_MIN, start_ts, start_ts, 0) < 0 &&
                av_seek_frame(fmt, stream_index, start_ts, AVSEEK_FLAG_BACKWARD) < 0) {
                LOG_ERROR("video texture: cannot rewind to loop");
                return false;
            }
#if MURAL_ISOLATED_VIDEO
            if (renewDue()) {
                renewDevice();
                continue;
            }
#endif
            avcodec_flush_buffers(codec);
        }
        LOG_ERROR("video texture: stream yields no frames");
        return false;
    }

    bool convert(std::uint8_t* dst) {
        sws = sws_getCachedContext(sws,
                                   frame->width,
                                   frame->height,
                                   (AVPixelFormat)frame->format,
                                   width,
                                   height,
                                   AV_PIX_FMT_RGBA,
                                   SWS_BILINEAR,
                                   nullptr,
                                   nullptr,
                                   nullptr);
        if (sws == nullptr) return false;
        // Honour the stream's matrix and range (BT.709 HD video would come out
        // with shifted colours under swscale's BT.601 default).
        const int cs        = frame->colorspace == AVCOL_SPC_UNSPECIFIED
                                  ? (height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601)
                                  : (int)frame->colorspace;
        const int src_range = frame->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
        sws_setColorspaceDetails(sws,
                                 sws_getCoefficients(cs),
                                 src_range,
                                 sws_getCoefficients(SWS_CS_DEFAULT),
                                 1,
                                 0,
                                 1 << 16,
                                 1 << 16);
        uint8_t* planes[4]  = { dst, nullptr, nullptr, nullptr };
        int      strides[4] = { width * 4, 0, 0, 0 };
        return sws_scale(sws, frame->data, frame->linesize, 0, frame->height, planes, strides) ==
               height;
    }

    // Mural: the frame as NV12 in one 8-bit plane: luma rows, then interleaved chroma rows.
    bool logged_mode { false };

    bool convertNv12(std::uint8_t* dst) {
        const int w = width, h = height, ch = (h + 1) / 2, cw = 2 * ((w + 1) / 2);
        const AVFrame* src = frame;
        if (frame->hw_frames_ctx) {
            const auto* hwfc = reinterpret_cast<const AVHWFramesContext*>(frame->hw_frames_ctx->data);
            if (hwfc->sw_format == AV_PIX_FMT_NV12) {
                // straight from the GPU into the upload slot
                AVFrame* out  = av_frame_alloc();
                if (! out) return false;
                out->format      = AV_PIX_FMT_NV12;
                out->width       = w;
                out->height      = h;
                out->data[0]     = dst;
                out->data[1]     = dst + (size_t)slot_w * h;
                out->linesize[0] = slot_w;
                out->linesize[1] = slot_w;
                out->buf[0] = av_buffer_create(dst, (size_t)slot_w * slot_h, NoFree, nullptr, 0);
                const int r = out->buf[0] ? av_hwframe_transfer_data(out, frame, 0) : AVERROR(ENOMEM);
                av_frame_free(&out);
                if (r < 0) {
                    LOG_ERROR("video: GPU frame download failed: %s", AvError(r).c_str());
                    return false;
                }
                return true;
            }
            if (! sw) sw = av_frame_alloc();
            if (! sw) return false;
            if (const int r = av_hwframe_transfer_data(sw, frame, 0); r < 0) {
                LOG_ERROR("video: GPU frame download failed: %s", AvError(r).c_str());
                return false;
            }
            src = sw;
        }
        if (src->format == AV_PIX_FMT_NV12) {
            for (int y = 0; y < h; y++)
                std::memcpy(dst + (size_t)y * slot_w, src->data[0] + (size_t)y * src->linesize[0], (size_t)w);
            for (int y = 0; y < ch; y++)
                std::memcpy(dst + (size_t)(h + y) * slot_w, src->data[1] + (size_t)y * src->linesize[1], (size_t)cw);
            return true;
        }
        sws = sws_getCachedContext(sws, src->width, src->height, (AVPixelFormat)src->format, w, h,
                                   AV_PIX_FMT_NV12, SWS_POINT, nullptr, nullptr, nullptr);
        if (sws == nullptr) return false;
        uint8_t* planes[4]  = { dst, dst + (size_t)slot_w * h, nullptr, nullptr };
        int      strides[4] = { slot_w, slot_w, 0, 0 };
        return sws_scale(sws, src->data, src->linesize, 0, src->height, planes, strides) == h;
    }

    // Mural: puts the decoded picture into `out` as an NV12 Vulkan frame on the renderer's
    // device: GPU-decoded frames are moved as they are, others converted and uploaded.
    bool toGpu(AVFrame* out) {
        av_frame_unref(out);
        if (frame->hw_frames_ctx) {
            const auto* hwfc = reinterpret_cast<const AVHWFramesContext*>(frame->hw_frames_ctx->data);
            if (frame->format == AV_PIX_FMT_VULKAN && hwfc->sw_format == AV_PIX_FMT_NV12) {
                if (! logged_mode) {
                    logged_mode = true;
                    gpu_decoded = true;
                    LOG_INFO("video: decoding on the GPU (Vulkan Video), frames stay on the GPU");
                }
                av_frame_move_ref(out, frame);
                return true;
            }
        }
        if (! logged_mode) {
            logged_mode = true;
            LOG_INFO("video: decoding %s, uploading frames to the GPU",
                     frame->hw_frames_ctx ? "on the GPU (not NV12)" : "in software");
        }
        // software NV12 picture of width x height
        const AVFrame* src = frame;
        if (frame->hw_frames_ctx) {
            if (! sw) sw = av_frame_alloc();
            if (! sw) return false;
            av_frame_unref(sw);
            if (const int r = av_hwframe_transfer_data(sw, frame, 0); r < 0) {
                LOG_ERROR("video: GPU frame download failed: %s", AvError(r).c_str());
                return false;
            }
            src = sw;
        }
        if (src->format != AV_PIX_FMT_NV12 || src->width != width || src->height != height) {
            if (! nv12) {
                nv12 = av_frame_alloc();
                if (! nv12) return false;
                nv12->format = AV_PIX_FMT_NV12;
                nv12->width  = width;
                nv12->height = height;
                if (av_frame_get_buffer(nv12, 0) < 0) return false;
            }
            sws = sws_getCachedContext(sws, src->width, src->height, (AVPixelFormat)src->format,
                                       width, height, AV_PIX_FMT_NV12, SWS_POINT, nullptr,
                                       nullptr, nullptr);
            if (sws == nullptr) return false;
            if (sws_scale(sws, src->data, src->linesize, 0, src->height, nv12->data,
                          nv12->linesize) != height)
                return false;
            src = nv12;
        }
        if (! upload_fc) {
            upload_fc = av_hwframe_ctx_alloc(gpu_dev ? gpu_dev : hw_dev);
            if (! upload_fc) return false;
            auto* fc      = reinterpret_cast<AVHWFramesContext*>(upload_fc->data);
            fc->format    = AV_PIX_FMT_VULKAN;
            fc->sw_format = AV_PIX_FMT_NV12;
            fc->width     = width;
            fc->height    = height;
            if (const int r = av_hwframe_ctx_init(upload_fc); r < 0) {
                LOG_ERROR("video: cannot create GPU upload frames: %s", AvError(r).c_str());
                av_buffer_unref(&upload_fc);
                return false;
            }
        }
        if (const int r = av_hwframe_get_buffer(upload_fc, out, 0); r < 0) {
            LOG_ERROR("video: no GPU frame for upload: %s", AvError(r).c_str());
            return false;
        }
        if (const int r = av_hwframe_transfer_data(out, src, 0); r < 0) {
            LOG_ERROR("video: GPU frame upload failed: %s", AvError(r).c_str());
            av_frame_unref(out);
            return false;
        }
        return true;
    }

    // Mural: replaces the GPU decoder by a multithreaded software one, from the first frame.
    bool reopenSoftware() {
        const AVStream* st = fmt->streams[stream_index];
        const AVCodec*  c  = avcodec_find_decoder(st->codecpar->codec_id);
        avcodec_free_context(&codec);
#if MURAL_ISOLATED_VIDEO
        if (! iso_mode) // the own device still carries the frames to the renderer
#endif
            av_buffer_unref(&hw_dev);
        hw_name = nullptr;
        codec   = c ? avcodec_alloc_context3(c) : nullptr;
        if (! codec || avcodec_parameters_to_context(codec, st->codecpar) < 0) return false;
        codec->thread_count = SoftwareThreads(width, height);
        if (const int r = avcodec_open2(codec, c, nullptr); r < 0) {
            LOG_ERROR("video: software decoder would not open: %s", AvError(r).c_str());
            return false;
        }
        if (avformat_seek_file(fmt, stream_index, INT64_MIN, start_ts, start_ts, 0) < 0)
            av_seek_frame(fmt, stream_index, start_ts, AVSEEK_FLAG_BACKWARD);
        LOG_INFO("video: decoding in software (%d threads)", codec->thread_count);
        return true;
    }

#if MURAL_ISOLATED_VIDEO
    // Mural: opens a GPU decoder for `device` (Options::isolated / renewal).
    AVCodecContext* openHwCodec(AVBufferRef* device) {
        const AVStream* st = fmt->streams[stream_index];
        const AVCodec*  c  = avcodec_find_decoder(st->codecpar->codec_id);
        AVCodecContext* ctx = c ? avcodec_alloc_context3(c) : nullptr;
        if (! ctx) return nullptr;
        if (avcodec_parameters_to_context(ctx, st->codecpar) < 0) {
            avcodec_free_context(&ctx);
            return nullptr;
        }
        ctx->hw_device_ctx = av_buffer_ref(device);
        ctx->get_format    = PickFormat;
        ctx->thread_count  = 1;
        if (const int r = avcodec_open2(ctx, c, nullptr); r < 0) {
            LOG_ERROR("video: GPU decoder would not open on the new device: %s", AvError(r).c_str());
            avcodec_free_context(&ctx);
        }
        return ctx;
    }

    bool renewDue() const {
        return iso_mode && hw_name != nullptr && opts.renew_seconds > 0.0 &&
               std::chrono::duration<double>(std::chrono::steady_clock::now() - iso_since).count() >=
                   opts.renew_seconds;
    }

    // Mural: replaces the decode device (and decoder) by a new one at a loop point; the old
    // device is released on another thread. On any failure the old one simply carries on.
    void renewDevice() {
        iso_since           = std::chrono::steady_clock::now();
        const auto t0       = iso_since;
        AVBufferRef* nref   = nullptr;
        if (! CreateIsoDevice(opts, &nref)) {
            avcodec_flush_buffers(codec);
            return;
        }
        IsoDevice       nd;
        AVCodecContext* nc = nd.Init(nref, shared, (u64)slot_w * (u64)slot_h) ? openHwCodec(nref) : nullptr;
        if (! nc) {
            nd.Free();
            av_buffer_unref(&nref);
            avcodec_flush_buffers(codec);
            LOG_ERROR("video: could not renew the decode device; keeping the current one");
            return;
        }
        avcodec_free_context(&codec);
        av_buffer_unref(&upload_fc);
        av_frame_unref(iso_frame);
        iso.Free();
        iso          = nd;
        codec        = nc;
        AVBufferRef* old = hw_dev;
        hw_dev       = nref;
        if (reaper.joinable()) reaper.join();
        reaper = std::thread([old]() mutable { av_buffer_unref(&old); });
        LOG_INFO("video: renewed the decode device (%.0f ms); the driver's memory for the old one is given back",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }

    // Mural: the decoded picture into shared buffer `slot` (GPU frames copied on the GPU,
    // others uploaded to the decode device first).
    bool isoWrite(int slot) {
        if (! iso_frame && ! (iso_frame = av_frame_alloc())) return false;
        if (! toGpu(iso_frame)) return false;
        const bool ok = iso.Copy(iso_frame, slot, (u32)width, (u32)height, (u32)slot_w);
        av_frame_unref(iso_frame);
        if (ok && ! iso_logged) {
            iso_logged = true;
            LOG_INFO("video: first frame copied to the renderer on the GPU (own decode device, renewed every %.0f min)",
                     opts.renew_seconds / 60.0);
        }
        return ok;
    }
#endif

    int freeSlotLocked() const {
        for (usize i = 0; i < slot_state.size(); i++)
            if (slot_state[i] == SlotState::Free) return (int)i;
        return -1;
    }

    void run() {
        double loop_base = 0.0; // stream time where the current loop starts
        double loop_end  = 0.0; // end of the last frame seen in this loop
        int    skip_run  = 0;
        while (true) {
            int    slot = -1;
            double want = 0.0;
            {
                std::unique_lock<std::mutex> lk(mtx);
                cv.wait(lk, [&] {
                    return stop || freeSlotLocked() >= 0;
                });
                if (stop) return;
                slot = freeSlotLocked();
                want = target;
            }

            bool looped = false;
            if (! decodeNext(looped)) {
                failed = true;
                return;
            }
            if (! first_checked) {
                first_checked = true;
                if (hw_name && ! frame->hw_frames_ctx && StrictHardware()) {
                    // The GPU decoder did not start (FFmpeg fell back to software on one thread).
                    // On the renderer's shared device that ends the process, so Mural retries with
                    // a separate decoder device; there, the video is reopened for multithreaded
                    // software decoding (the GPU can't decode this video).
                    if (gpu_dev && hw_dev && hw_dev->data == gpu_dev->data) {
                        LOG_ERROR("video: %s did not start on the renderer's device", hw_name);
                        failed = true;
                        return;
                    }
                    LOG_INFO("video: %s cannot decode this video; switching to software decoding", hw_name);
                    av_frame_unref(frame);
                    if (! reopenSoftware()) {
                        failed = true;
                        return;
                    }
                    continue;
                }
                if (! gpu_dev)
                    LOG_INFO("video: decoding %s%s", frame->hw_frames_ctx ? "on the GPU, " : "in software",
                             frame->hw_frames_ctx ? (hw_name ? hw_name : "") : "");
            }
            if (looped) {
                if (loop_end <= 0.0) loop_end = nominal_frame;
                loop_base += loop_end;
                loop_length = loop_end;
                loop_end    = 0.0;
            }

            const i64    ts  = frame->best_effort_timestamp != AV_NOPTS_VALUE
                                   ? frame->best_effort_timestamp
                                   : frame->pts;
            const double rel = ts == AV_NOPTS_VALUE
                                   ? loop_end
                                   : std::max(0.0, (double)(ts - start_ts) * av_q2d(time_base));
            const double dur =
                frame->duration > 0 ? (double)frame->duration * av_q2d(time_base) : nominal_frame;
            loop_end = std::max(loop_end, rel + dur);

            // Far behind the clock (e.g. a mirrored screen resumed): jump whole
            // loops instead of decoding through them.
            const double len = loop_length.load();
            if (len > 0.0 && want - (loop_base + rel) > len + kSkipBehind)
                loop_base += std::floor((want - (loop_base + rel)) / len) * len;

            const double at = loop_base + rel;
            if (at + dur < want - kSkipBehind && skip_run < kMaxSkipRun) {
                skip_run++;
                av_frame_unref(frame);
                continue;
            }
            skip_run = 0;

            const bool ok =
#if MURAL_ISOLATED_VIDEO
                iso_mode    ? isoWrite(slot) :
#endif
                gpu_dev     ? toGpu(gpu_slots[(usize)slot])
                            : opts.nv12 ? convertNv12(slot_ptrs[(usize)slot])
                                        : convert(slot_ptrs[(usize)slot]);
            av_frame_unref(frame);
            if (! ok) {
                LOG_ERROR("video texture: pixel conversion failed");
                failed = true;
                return;
            }
            {
                std::lock_guard<std::mutex> lk(mtx);
                slot_state[(usize)slot] = SlotState::Ready;
                slot_time[(usize)slot]  = at;
            }
        }
    }
};

VideoDecoder::VideoDecoder(): m(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() = default;

i32    VideoDecoder::Width() const { return m->width; }
i32    VideoDecoder::SlotWidth() const { return m->slot_w; }
i32    VideoDecoder::SlotHeight() const { return m->slot_h; }
bool   VideoDecoder::Bt709() const { return m->bt709; }
bool   VideoDecoder::FullRange() const { return m->full_range; }
double VideoDecoder::FrameRate() const { return m->fps; }
bool   VideoDecoder::Hardware() const { return m->hw_dev != nullptr; }

void* VideoDecoder::SlotFrame(int slot) const {
    if (slot < 0 || (usize)slot >= m->gpu_slots.size()) return nullptr;
    return m->gpu_slots[(usize)slot];
}
i32    VideoDecoder::Height() const { return m->height; }
double VideoDecoder::LoopLength() const { return m->loop_length.load(); }
bool   VideoDecoder::Failed() const { return m->failed.load(); }

std::string VideoDecoder::Description() const {
    char buf[160];
    std::snprintf(buf,
                  sizeof(buf),
                  "%s %dx%d %s%s",
                  m->codec->codec ? m->codec->codec->name : "?",
                  m->width,
                  m->height,
                  m->fmt->iformat ? m->fmt->iformat->name : "?",
                  m->hw_dev ? (m->hw_name && std::string(m->hw_name) == "VA-API"
                                   ? ", GPU decoding requested (VA-API)"
                                   : ", GPU decoding requested (Vulkan Video)")
                            : ", software decoding");
    return buf;
}

double VideoDecoder::SlotTime(int slot) const {
    std::lock_guard<std::mutex> lk(m->mtx);
    if (slot < 0 || (usize)slot >= m->slot_time.size()) return -1.0;
    return m->slot_time[(usize)slot];
}

std::unique_ptr<VideoDecoder> VideoDecoder::Open(std::shared_ptr<fs::IBinaryStream> stream,
                                                 i64 offset, i64 size, std::string* err) {
    return Open(std::move(stream), offset, size, err, Options {});
}

std::unique_ptr<VideoDecoder> VideoDecoder::Open(std::shared_ptr<fs::IBinaryStream> stream,
                                                 i64 offset, i64 size, std::string* err,
                                                 Options opts) {
    auto fail = [err](std::string why) -> std::unique_ptr<VideoDecoder> {
        if (err) *err = std::move(why);
        return nullptr;
    };
    if (! stream) return fail("cannot open the texture file");
    if (offset < 0 || size <= 0 || offset + size > (i64)stream->Size())
        return fail("video payload lies outside the texture file");

    std::unique_ptr<VideoDecoder> dec(new VideoDecoder());
    auto&                         d = *dec->m;
    d.opts                          = opts;
    d.io                            = SliceIo { std::move(stream), offset, size, 0 };

    constexpr int io_buf_size = 64 * 1024;
    auto*         io_buf      = static_cast<unsigned char*>(av_malloc(io_buf_size));
    if (io_buf == nullptr) return fail("out of memory");
    d.avio =
        avio_alloc_context(io_buf, io_buf_size, 0, &d.io, &SliceIo::Read, nullptr, &SliceIo::Seek);
    if (d.avio == nullptr) {
        av_free(io_buf);
        return fail("out of memory");
    }

    d.fmt = avformat_alloc_context();
    if (d.fmt == nullptr) return fail("out of memory");
    d.fmt->pb = d.avio;
    d.fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    if (int r = avformat_open_input(&d.fmt, nullptr, nullptr, nullptr); r < 0) {
        // avformat_open_input frees the context on failure
        return fail("not a readable video container: " + AvError(r));
    }
    if (int r = avformat_find_stream_info(d.fmt, nullptr); r < 0)
        return fail("cannot read stream info: " + AvError(r));

    const AVCodec* codec = nullptr;
    d.stream_index       = av_find_best_stream(d.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (d.stream_index < 0 || codec == nullptr)
        return fail("no decodable video stream: " + AvError(d.stream_index));
    // Only the picture is used; audio tracks are never decoded.
    for (unsigned i = 0; i < d.fmt->nb_streams; i++)
        if ((int)i != d.stream_index) d.fmt->streams[i]->discard = AVDISCARD_ALL;

    AVStream* st = d.fmt->streams[d.stream_index];
    d.time_base  = st->time_base;
    d.start_ts   = st->start_time != AV_NOPTS_VALUE ? st->start_time : 0;
    if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0) {
        d.nominal_frame = av_q2d(av_inv_q(st->avg_frame_rate));
        d.fps           = av_q2d(st->avg_frame_rate);
    }
    {
        const auto* cp = st->codecpar;
        d.full_range   = cp->color_range == AVCOL_RANGE_JPEG;
        d.bt709        = cp->color_space == AVCOL_SPC_BT709 ||
                  (cp->color_space != AVCOL_SPC_BT470BG && cp->color_space != AVCOL_SPC_SMPTE170M &&
                   cp->height >= 720);
    }

    d.codec = avcodec_alloc_context3(codec);
    if (d.codec == nullptr) return fail("out of memory");
    if (int r = avcodec_parameters_to_context(d.codec, st->codecpar); r < 0)
        return fail("bad codec parameters: " + AvError(r));
    // A wallpaper should stay light: a few threads are plenty for one layer.
    d.codec->thread_count = SoftwareThreads(st->codecpar->width, st->codecpar->height);
    if (opts.shared_device && opts.nv12) {
        d.gpu_dev = av_buffer_ref(static_cast<AVBufferRef*>(opts.shared_device));
        if (! d.gpu_dev) return fail("out of memory");
    }
#if MURAL_ISOLATED_VIDEO
    if (opts.isolated) {
        if (! opts.nv12 || ! opts.hardware) return fail("a decode device of its own needs NV12 GPU decoding");
        if (BeyondGpuDecoders(st->codecpar)) return fail("too large for GPU video decoders");
        if (! CodecHasHw(codec, AV_HWDEVICE_TYPE_VULKAN))
            return fail(std::string("no Vulkan video decoding for ") + codec->name);
        if (! CreateIsoDevice(opts, &d.hw_dev)) return fail("no decode device of its own");
        d.iso_mode             = true;
        d.iso_since            = std::chrono::steady_clock::now();
        d.hw_name              = "Vulkan Video";
        d.codec->hw_device_ctx = av_buffer_ref(d.hw_dev);
        d.codec->get_format    = PickFormat;
        d.codec->thread_count  = 1;
    } else
#endif
    if (opts.hardware && BeyondGpuDecoders(st->codecpar)) {
        LOG_INFO("video: %dx%d %s is larger than GPU video decoders take; decoding in software (%d threads)",
                 st->codecpar->width, st->codecpar->height, codec->name, d.codec->thread_count);
    } else if (opts.hardware) {
        // Mural: Vulkan Video when this codec supports it and the driver offers it, else VA-API
        // (AMD/Intel drivers without Vulkan Video), else software
        const bool can    = CodecHasHw(codec, AV_HWDEVICE_TYPE_VULKAN);
        const bool can_va = CodecHasHw(codec, AV_HWDEVICE_TYPE_VAAPI);
        if (can && d.gpu_dev) {
            // Mural: decode on the renderer's own device; frames never leave the GPU
            d.hw_dev               = av_buffer_ref(d.gpu_dev);
            d.hw_name              = "Vulkan Video";
            d.codec->hw_device_ctx = av_buffer_ref(d.hw_dev);
            d.codec->get_format    = PickFormat;
            d.codec->thread_count  = 1;
        } else if (d.gpu_dev) {
            LOG_INFO("video: no Vulkan video decoding for %s, decoding in software", codec->name);
        } else if (can && CreateVulkanVideoDevice(&d.hw_dev)) {
            d.hw_name              = "Vulkan Video";
            d.codec->hw_device_ctx = av_buffer_ref(d.hw_dev);
            d.codec->get_format    = PickFormat;
            d.codec->thread_count  = 1;
        } else if (can_va &&
                   av_hwdevice_ctx_create(&d.hw_dev, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0) >= 0) {
            d.hw_name              = "VA-API";
            d.codec->hw_device_ctx = av_buffer_ref(d.hw_dev);
            d.codec->get_format    = PickFormat;
            d.codec->thread_count  = 1;
        } else {
            LOG_INFO("video: no GPU video decoding for %s here (no Vulkan Video or VA-API), decoding in software",
                     codec->name);
        }
    }
    if (int r = avcodec_open2(d.codec, codec, nullptr); r < 0) {
        if (! d.hw_dev)
            return fail(std::string("cannot open the ") + codec->name + " decoder: " + AvError(r));
#if MURAL_ISOLATED_VIDEO
        if (d.iso_mode) return fail("the GPU decoder would not open on its own device: " + AvError(r));
#endif
        const bool on_shared = d.gpu_dev && d.hw_dev->data == d.gpu_dev->data;
        if (StrictHardware() && on_shared)
            return fail(std::string(d.hw_name ? d.hw_name : "GPU") + " decoder would not open");
        LOG_INFO("video: GPU decoder would not open (%s), decoding in software", AvError(r).c_str());
        avcodec_free_context(&d.codec);
        av_buffer_unref(&d.hw_dev);
        d.hw_name = nullptr;
        d.codec = avcodec_alloc_context3(codec);
        if (d.codec == nullptr || avcodec_parameters_to_context(d.codec, st->codecpar) < 0)
            return fail("out of memory");
        d.codec->thread_count = SoftwareThreads(d.codec->width, d.codec->height);
        if (int r2 = avcodec_open2(d.codec, codec, nullptr); r2 < 0)
            return fail(std::string("cannot open the ") + codec->name + " decoder: " + AvError(r2));
    }

    d.width  = d.codec->width;
    d.height = d.codec->height;
    if (d.width <= 0 || d.height <= 0 || d.width > 8192 || d.height > 8192)
        return fail("unsupported video size " + std::to_string(d.width) + "x" +
                    std::to_string(d.height));

    d.slot_w = opts.nv12 ? (d.width + 1) / 2 * 2 : d.width * 4;
    d.slot_h = opts.nv12 ? d.height + (d.height + 1) / 2 : d.height;

    d.pkt   = av_packet_alloc();
    d.frame = av_frame_alloc();
    if (d.pkt == nullptr || d.frame == nullptr) return fail("out of memory");
    return dec;
}

bool VideoDecoder::StartGpu(int count) {
    if (m->worker.joinable() || count < 2 || ! m->gpu_dev) return false;
    m->gpu_slots.assign((usize)count, nullptr);
    for (auto*& f : m->gpu_slots)
        if (! (f = av_frame_alloc())) return false;
    m->slot_state.assign((usize)count, SlotState::Free);
    m->slot_time.assign((usize)count, 0.0);
    m->worker = std::thread([this] {
        m->run();
    });
    return true;
}

bool VideoDecoder::Isolated() const {
#if MURAL_ISOLATED_VIDEO
    return m->iso_mode;
#else
    return false;
#endif
}

bool VideoDecoder::StartShared(const std::vector<SharedBuffer>& buffers) {
#if MURAL_ISOLATED_VIDEO
    if (m->worker.joinable() || buffers.size() < 2 || ! m->iso_mode) return false;
    for (const auto& b : buffers) {
        SharedBuffer own = b;
        own.fd           = dup(b.fd);
        if (own.fd < 0) return false;
        m->shared.push_back(own);
    }
    if (! m->iso.Init(m->hw_dev, m->shared, (u64)m->slot_w * (u64)m->slot_h)) {
        LOG_ERROR("video: cannot share frame memory with the decode device");
        m->iso.Free();
        return false;
    }
    m->slot_state.assign(buffers.size(), SlotState::Free);
    m->slot_time.assign(buffers.size(), 0.0);
    m->worker = std::thread([this] {
        m->run();
    });
    return true;
#else
    (void)buffers;
    return false;
#endif
}

bool VideoDecoder::Start(std::vector<std::uint8_t*> slots) {
    if (m->worker.joinable() || slots.size() < 2) return false;
    for (auto* p : slots)
        if (p == nullptr) return false;
    m->slot_ptrs = std::move(slots);
    m->slot_state.assign(m->slot_ptrs.size(), SlotState::Free);
    m->slot_time.assign(m->slot_ptrs.size(), 0.0);
    m->worker = std::thread([this] {
        m->run();
    });
    return true;
}

int VideoDecoder::Acquire(double t) {
    // Tolerance for clocks that land a hair before a frame's timestamp.
    constexpr double eps = 1e-4;
    int              best;
    {
        std::lock_guard<std::mutex> lk(m->mtx);
        m->target = t;
        best      = -1;
        for (usize i = 0; i < m->slot_state.size(); i++) {
            if (m->slot_state[i] != SlotState::Ready || m->slot_time[i] > t + eps) continue;
            if (best < 0 || m->slot_time[i] > m->slot_time[(usize)best]) best = (int)i;
        }
        if (best >= 0) {
            // Frames older than the chosen one will never be displayed.
            for (usize i = 0; i < m->slot_state.size(); i++)
                if (m->slot_state[i] == SlotState::Ready &&
                    m->slot_time[i] < m->slot_time[(usize)best])
                    m->slot_state[i] = SlotState::Free;
            if (m->shown >= 0) m->slot_state[(usize)m->shown] = SlotState::Free;
            m->slot_state[(usize)best] = SlotState::Shown;
            m->shown                   = best;
        }
    }
    m->cv.notify_all();
    return best;
}
