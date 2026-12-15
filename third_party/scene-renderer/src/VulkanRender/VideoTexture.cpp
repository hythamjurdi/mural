#include "VideoTexture.hpp"

#include "Fs/VFS.h"
#include "Utils/Logging.h"
#include "Vulkan/Device.hpp"
#include "Vulkan/TextureCache.hpp"
#include "Core/ArrayHelper.hpp"
#include "MediaArt.hpp"

#if WEKDE_HAVE_FFMPEG
#    include "Video/VideoDecoder.hpp"
extern "C" {
#    include <libavutil/hwcontext.h>
#    include <libavutil/hwcontext_vulkan.h>
#    include <libavutil/version.h>
#    include <libavutil/frame.h>
}
// Mural: FFmpeg decodes on the renderer's device (qf[] needs lavu 59.34; lock_queue lets it
// share our queue mutex — it is gone in lavu 62, where this path is left out for now).
#    if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(59, 34, 100) && \
        (! defined(FF_API_VULKAN_SYNC_QUEUES) || FF_API_VULKAN_SYNC_QUEUES)
#        define MURAL_SHARED_VIDEO 1
#    else
#        define MURAL_SHARED_VIDEO 0
#    endif
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <mutex>

namespace
{
// Mural: a video wallpaper process (mural-scene --video) has nothing else to show, so a dead
// video ends it; Mural then retries with a separate decoder device or mpv.
void VideoFatal() {
    if (std::getenv("MURAL_VIDEO_EXIT_ON_FAIL") == nullptr) return;
    LOG_ERROR("video: giving up so Mural can fall back");
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(3);
}
} // namespace

using namespace wallpaper;
using namespace wallpaper::vulkan;


#if WEKDE_HAVE_FFMPEG && MURAL_SHARED_VIDEO
namespace
{
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wdeprecated-declarations"
// FFmpeg submits (decode, frame setup) under the same mutex as the renderer's submits
void LockQueue(AVHWDeviceContext* ctx, uint32_t, uint32_t) {
    static_cast<std::mutex*>(ctx->user_opaque)->lock();
}
void UnlockQueue(AVHWDeviceContext* ctx, uint32_t, uint32_t) {
    static_cast<std::mutex*>(ctx->user_opaque)->unlock();
}

// An FFmpeg Vulkan device context wrapping the renderer's own instance, device and queues.
AVBufferRef* CreateSharedVideoDevice(const Device& device) {
    const auto& v = device.video_interop();
    if (! v.enabled) return nullptr;
    AVBufferRef* ref = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_VULKAN);
    if (! ref) return nullptr;
    auto* ctx = reinterpret_cast<AVHWDeviceContext*>(ref->data);
    auto* hw  = static_cast<AVVulkanDeviceContext*>(ctx->hwctx);
    hw->get_proc_addr               = v.get_proc_addr;
    hw->inst                        = v.instance;
    hw->phys_dev                    = *device.gpu();
    hw->act_dev                     = *device.handle();
    hw->device_features             = v.features;
    hw->enabled_inst_extensions     = v.inst_ext_ptrs.data();
    hw->nb_enabled_inst_extensions  = (int)v.inst_ext_ptrs.size();
    hw->enabled_dev_extensions      = v.dev_ext_ptrs.data();
    hw->nb_enabled_dev_extensions   = (int)v.dev_ext_ptrs.size();

    const uint32_t gfx   = device.graphics_queue().family_index;
    const auto     props = device.gpu().GetQueueFamilyProperties();
    const VkQueueFlags gfx_flags =
        props[gfx].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT);
    hw->nb_qf = 0;
    hw->qf[hw->nb_qf++] = AVVulkanDeviceQueueFamily { (int)gfx, 1, (VkQueueFlagBits)gfx_flags,
                                                      (VkVideoCodecOperationFlagBitsKHR)0 };
    if (v.decode_family != UINT32_MAX)
        hw->qf[hw->nb_qf++] =
            AVVulkanDeviceQueueFamily { (int)v.decode_family, 1, VK_QUEUE_VIDEO_DECODE_BIT_KHR,
                                        (VkVideoCodecOperationFlagBitsKHR)0 };
    hw->lock_queue   = LockQueue;
    hw->unlock_queue = UnlockQueue;
    ctx->user_opaque = &device.queue_mutex();
    if (const int r = av_hwdevice_ctx_init(ref); r < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE] {};
        av_strerror(r, buf, sizeof(buf));
        LOG_ERROR("video: FFmpeg cannot use the renderer's device (%s)", buf);
        av_buffer_unref(&ref);
        return nullptr;
    }
    return ref;
}
#    pragma GCC diagnostic pop
} // namespace
#endif


#if WEKDE_HAVE_FFMPEG && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(59, 34, 100)
#    define MURAL_LEAN_DECODE_DEVICE 1
namespace
{
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wdeprecated-declarations"
// Mural: a minimal Vulkan device for video decoding only - one decode queue and one queue for
// copies, on the renderer's instance and GPU - for VideoDecoder::Options::isolated. Much lighter
// than a device FFmpeg makes itself (its own instance and every queue of every family).
struct LeanDevice {
    std::mutex                                   mtx;
    VkDevice                                     dev { VK_NULL_HANDLE };
    PFN_vkDestroyDevice                          destroy { nullptr };
    VkPhysicalDeviceFeatures2                    features {};
    VkPhysicalDeviceVulkan11Features             f11 {};
    VkPhysicalDeviceVulkan12Features             f12 {};
    VkPhysicalDeviceVulkan13Features             f13 {};
    VkPhysicalDeviceVideoMaintenance1FeaturesKHR vm1 {};
};
void LockLean(AVHWDeviceContext* ctx, uint32_t, uint32_t) {
    static_cast<LeanDevice*>(ctx->user_opaque)->mtx.lock();
}
void UnlockLean(AVHWDeviceContext* ctx, uint32_t, uint32_t) {
    static_cast<LeanDevice*>(ctx->user_opaque)->mtx.unlock();
}
void FreeLean(AVHWDeviceContext* ctx) {
    auto* l = static_cast<LeanDevice*>(ctx->user_opaque);
    if (l->dev && l->destroy) l->destroy(l->dev, nullptr);
    delete l;
}

AVBufferRef* CreateLeanDecodeDevice(const Device& device) {
    const auto& v = device.video_interop();
    if (! v.available || ! v.get_proc_addr) return nullptr;
    auto gipa = v.get_proc_addr;
    auto create = reinterpret_cast<PFN_vkCreateDevice>(gipa(v.instance, "vkCreateDevice"));
    auto gdpa   = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(v.instance, "vkGetDeviceProcAddr"));
    if (! create || ! gdpa) return nullptr;

    auto* l     = new LeanDevice;
    l->features = v.features;
    l->f11      = v.f11;
    l->f12      = v.f12;
    l->f13      = v.f13;
    l->vm1      = v.vm1;
    l->features.pNext = &l->f11;
    l->f11.pNext      = &l->f12;
    l->f12.pNext      = &l->f13;
    l->f13.pNext      = v.f13.pNext ? &l->vm1 : nullptr;
    l->vm1.pNext      = nullptr;

    const uint32_t gfx   = device.graphics_queue().family_index;
    const float    prio  = 0.0f;
    std::vector<VkDeviceQueueCreateInfo> queues;
    queues.push_back({ .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                       .queueFamilyIndex = gfx, .queueCount = 1, .pQueuePriorities = &prio });
    if (v.decode_family != UINT32_MAX && v.decode_family != gfx)
        queues.push_back({ .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                           .queueFamilyIndex = v.decode_family, .queueCount = 1, .pQueuePriorities = &prio });
    const VkDeviceCreateInfo dci { .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                   .pNext                   = &l->features,
                                   .queueCreateInfoCount    = (uint32_t)queues.size(),
                                   .pQueueCreateInfos       = queues.data(),
                                   .enabledExtensionCount   = (uint32_t)v.lean_ext_ptrs.size(),
                                   .ppEnabledExtensionNames = v.lean_ext_ptrs.data() };
    if (const VkResult r = create(*device.gpu(), &dci, nullptr, &l->dev); r != VK_SUCCESS) {
        LOG_ERROR("video: cannot create a decode device (%d)", (int)r);
        delete l;
        return nullptr;
    }
    l->destroy = reinterpret_cast<PFN_vkDestroyDevice>(gdpa(l->dev, "vkDestroyDevice"));

    AVBufferRef* ref = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_VULKAN);
    if (! ref) {
        if (l->destroy) l->destroy(l->dev, nullptr);
        delete l;
        return nullptr;
    }
    auto* ctx = reinterpret_cast<AVHWDeviceContext*>(ref->data);
    auto* hw  = static_cast<AVVulkanDeviceContext*>(ctx->hwctx);
    ctx->user_opaque               = l;
    ctx->free                      = FreeLean; // destroys the device with the context
    hw->get_proc_addr              = gipa;
    hw->inst                       = v.instance;
    hw->phys_dev                   = *device.gpu();
    hw->act_dev                    = l->dev;
    hw->device_features            = l->features;
    hw->enabled_inst_extensions    = v.inst_ext_ptrs.data();
    hw->nb_enabled_inst_extensions = (int)v.inst_ext_ptrs.size();
    hw->enabled_dev_extensions     = v.lean_ext_ptrs.data();
    hw->nb_enabled_dev_extensions  = (int)v.lean_ext_ptrs.size();
    const auto props = device.gpu().GetQueueFamilyProperties();
    hw->nb_qf        = 0;
    hw->qf[hw->nb_qf++] = AVVulkanDeviceQueueFamily {
        (int)gfx, 1,
        (VkQueueFlagBits)(props[gfx].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT)),
        (VkVideoCodecOperationFlagBitsKHR)0 };
    if (v.decode_family != UINT32_MAX)
        hw->qf[hw->nb_qf++] = AVVulkanDeviceQueueFamily { (int)v.decode_family, 1, VK_QUEUE_VIDEO_DECODE_BIT_KHR,
                                                          (VkVideoCodecOperationFlagBitsKHR)0 };
#    if FF_API_VULKAN_SYNC_QUEUES
    hw->lock_queue   = LockLean;
    hw->unlock_queue = UnlockLean;
#    endif
    if (const int r = av_hwdevice_ctx_init(ref); r < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE] {};
        av_strerror(r, buf, sizeof(buf));
        LOG_ERROR("video: FFmpeg cannot use the decode device (%s)", buf);
        av_buffer_unref(&ref);
        return nullptr;
    }
    return ref;
}
#    pragma GCC diagnostic pop
} // namespace
#else
#    define MURAL_LEAN_DECODE_DEVICE 0
#endif

namespace wallpaper::vulkan
{

#if WEKDE_HAVE_FFMPEG

class VideoTexture : NoCopy, NoMove {
public:
    // Builds the GPU image and staging slots and starts the decoder. Returns
    // nullptr with the reason in *err when the video cannot be played.
    static std::unique_ptr<VideoTexture> Create(const Device& device, fs::VFS& vfs,
                                                const EmbeddedVideo& src,
                                                const TextureSample& sample, std::string* err) {
        // Mural: frames from a decode device of the decoder's own, renewed now and then (some
        // drivers keep growing memory per device while decoding). MURAL_VIDEO_SHARED=1 skips it.
        if (src.yuv && std::getenv("MURAL_VIDEO_SHARED") == nullptr) {
            std::string why;
            if (auto tex = CreateIsolated(device, vfs, src, sample, &why)) return tex;
            LOG_INFO("video: not using a decode device of its own (%s)", why.c_str());
        }
        std::unique_ptr<VideoTexture> tex(new VideoTexture());
        tex->m_device = &device;
        video::VideoDecoder::Options opts;
        opts.nv12      = src.yuv;
        opts.hardware  = src.yuv;
#    if MURAL_SHARED_VIDEO
        // Mural: decode on this renderer's device and copy frames on the GPU
        if (src.yuv) tex->m_hwdev = CreateSharedVideoDevice(device);
        opts.shared_device = tex->m_hwdev;
#    endif
        tex->m_decoder = video::VideoDecoder::Open(vfs.Open(src.path), src.offset, src.size, err, opts);
        if (! tex->m_decoder) return nullptr;
        // NV12 frames live in one 8-bit image: luma rows, then interleaved chroma rows
        const u32 w = src.yuv ? (u32)tex->m_decoder->SlotWidth() : (u32)tex->m_decoder->Width();
        const u32 h = src.yuv ? (u32)tex->m_decoder->SlotHeight() : (u32)tex->m_decoder->Height();

        const VkSamplerCreateInfo sampler_info {
            .sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .pNext                   = nullptr,
            .magFilter               = ToVkType(sample.magFilter),
            .minFilter               = ToVkType(sample.minFilter),
            .mipmapMode              = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU            = ToVkType(sample.wrapS),
            .addressModeV            = ToVkType(sample.wrapT),
            .addressModeW            = ToVkType(sample.wrapT),
            .anisotropyEnable        = false,
            .maxAnisotropy           = 1.0f,
            .compareEnable           = false,
            .compareOp               = VK_COMPARE_OP_NEVER,
            .minLod                  = 0.0f,
            .maxLod                  = 0.0f,
            .borderColor             = VK_BORDER_COLOR_INT_OPAQUE_BLACK,
            .unnormalizedCoordinates = false,
        };
        auto image = CreateImage(device,
                                 VkExtent3D { w, h, 1 },
                                 1,
                                 src.yuv ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM,
                                 sampler_info,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        if (! image) {
            if (err) *err = "cannot allocate the video image";
            return nullptr;
        }
        tex->m_image = std::move(*image);

#    if MURAL_SHARED_VIDEO
        if (tex->m_hwdev) {
            if (! tex->InitGpuCopy(w, h)) {
                if (err) *err = "cannot set up the GPU frame copy";
                return nullptr;
            }
            if (! tex->m_decoder->StartGpu(3)) {
                if (err) *err = "cannot start the video decoder";
                return nullptr;
            }
            tex->m_slots.slots = { ImageParameters(tex->m_image) };
            LOG_INFO("video texture: playing %s (frames stay on the GPU)",
                     tex->m_decoder->Description().c_str());
            return tex;
        }
#    endif

        // One slot on display, two being decoded ahead.
        constexpr usize            slot_count = 3;
        const VkDeviceSize         bytes      = (VkDeviceSize)w * h * (src.yuv ? 1 : 4);
        std::vector<std::uint8_t*> ptrs;
        for (usize i = 0; i < slot_count; i++) {
            VmaBufferParameters      buf;
            const VkBufferCreateInfo ci {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .pNext = nullptr,
                .size  = bytes,
                .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            };
            VmaAllocationCreateInfo vma_info {};
            vma_info.usage = VMA_MEMORY_USAGE_CPU_ONLY; // host visible + coherent
            void* mapped   = nullptr;
            if (vvk::CreateBuffer(device.vma_allocator(), ci, vma_info, buf.handle) != VK_SUCCESS ||
                buf.handle.MapMemory(&mapped) != VK_SUCCESS || mapped == nullptr) {
                if (err) *err = "cannot allocate video staging memory";
                return nullptr;
            }
            buf.req_size = (std::size_t)bytes;
            ptrs.push_back(static_cast<std::uint8_t*>(mapped));
            tex->m_staging.push_back(std::move(buf));
        }
        if (! tex->m_decoder->Start(std::move(ptrs))) {
            if (err) *err = "cannot start the video decoder";
            return nullptr;
        }
        tex->m_slots.slots = { ImageParameters(tex->m_image) };
        LOG_INFO("video texture: playing %s", tex->m_decoder->Description().c_str());
        return tex;
    }

    // Mural: Options::isolated. The decoder writes NV12 into these GPU buffers (exported to it
    // as fds) and RecordUpdate copies the shown one into the image, like the CPU slots.
    static std::unique_ptr<VideoTexture> CreateIsolated(const Device& device, fs::VFS& vfs,
                                                        const EmbeddedVideo& src,
                                                        const TextureSample& sample, std::string* err) {
        std::unique_ptr<VideoTexture> tex(new VideoTexture());
        tex->m_device = &device;
        video::VideoDecoder::Options opts;
        opts.nv12     = true;
        opts.hardware = true;
        opts.isolated = true;
        {
            VkPhysicalDeviceIDProperties idp { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
            VkPhysicalDeviceProperties2KHR p2 { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2_KHR,
                                                .pNext = &idp };
            device.gpu().GetProperties2KHR(p2);
            std::copy(std::begin(idp.deviceUUID), std::end(idp.deviceUUID), opts.device_uuid.begin());
        }
#    if MURAL_LEAN_DECODE_DEVICE
        opts.make_device = [&device]() -> void* { return CreateLeanDecodeDevice(device); };
#    endif
        if (const char* e = std::getenv("MURAL_VIDEO_RENEW_SECONDS"); e && std::atof(e) > 0.0)
            opts.renew_seconds = std::atof(e);
        tex->m_decoder = video::VideoDecoder::Open(vfs.Open(src.path), src.offset, src.size, err, opts);
        if (! tex->m_decoder || ! tex->m_decoder->Isolated()) return nullptr;
        const u32 w = (u32)tex->m_decoder->SlotWidth(), h = (u32)tex->m_decoder->SlotHeight();

        const VkSamplerCreateInfo sampler_info {
            .sType            = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter        = ToVkType(sample.magFilter),
            .minFilter        = ToVkType(sample.minFilter),
            .mipmapMode       = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU     = ToVkType(sample.wrapS),
            .addressModeV     = ToVkType(sample.wrapT),
            .addressModeW     = ToVkType(sample.wrapT),
            .maxAnisotropy    = 1.0f,
            .compareOp        = VK_COMPARE_OP_NEVER,
            .borderColor      = VK_BORDER_COLOR_INT_OPAQUE_BLACK,
        };
        auto image = CreateImage(device, VkExtent3D { w, h, 1 }, 1, VK_FORMAT_R8_UNORM, sampler_info,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        if (! image) {
            if (err) *err = "cannot allocate the video image";
            return nullptr;
        }
        tex->m_image = std::move(*image);

        // one slot on display, two being filled
        const auto&    dld   = device.handle().Dispatch();
        const VkDevice dev   = *device.handle();
        const auto     props = device.gpu().GetMemoryProperties().memoryProperties;
        std::vector<video::VideoDecoder::SharedBuffer> shared;
        for (int i = 0; i < 3; i++) {
            const VkExternalMemoryBufferCreateInfo ext {
                .sType       = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
            const VkBufferCreateInfo bci { .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                           .pNext       = &ext,
                                           .size        = (VkDeviceSize)w * h,
                                           .usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                           .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
            VkBuffer buf = VK_NULL_HANDLE;
            if (dld.vkCreateBuffer(dev, &bci, nullptr, &buf) != VK_SUCCESS) break;
            tex->m_shared_bufs.push_back(buf);
            const VkBufferMemoryRequirementsInfo2 rqi { .sType  = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
                                                        .buffer = buf };
            VkMemoryRequirements2 req2 { .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2 };
            dld.vkGetBufferMemoryRequirements2(dev, &rqi, &req2);
            const VkMemoryRequirements req = req2.memoryRequirements;
            u32 type = UINT32_MAX;
            for (u32 t = 0; t < props.memoryTypeCount && type == UINT32_MAX; t++)
                if ((req.memoryTypeBits & (1u << t)) &&
                    (props.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                    type = t;
            if (type == UINT32_MAX) break;
            const VkMemoryDedicatedAllocateInfo ded { .sType  = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                                                      .buffer = buf };
            const VkExportMemoryAllocateInfo exm { .sType       = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                                                   .pNext       = &ded,
                                                   .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
            const VkMemoryAllocateInfo mai { .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                             .pNext           = &exm,
                                             .allocationSize  = req.size,
                                             .memoryTypeIndex = type };
            VkDeviceMemory mem = VK_NULL_HANDLE;
            if (dld.vkAllocateMemory(dev, &mai, nullptr, &mem) != VK_SUCCESS) break;
            tex->m_shared_mems.push_back(mem);
            if (dld.vkBindBufferMemory(dev, buf, mem, 0) != VK_SUCCESS) break;
            const VkMemoryGetFdInfoKHR gfi { .sType      = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
                                             .memory     = mem,
                                             .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
            int fd = -1;
            if (dld.vkGetMemoryFdKHR(dev, &gfi, &fd) != VK_SUCCESS || fd < 0) break;
            shared.push_back({ fd, (std::uint64_t)req.size, type });
        }
        const bool started = shared.size() == 3 && tex->m_decoder->StartShared(shared);
        for (auto& sb : shared) close(sb.fd); // the decoder keeps copies
        if (! started) {
            if (err) *err = "cannot share frame memory with the decode device";
            tex->m_decoder.reset();
            return nullptr;
        }
        tex->m_slots.slots = { ImageParameters(tex->m_image) };
        LOG_INFO("video texture: playing %s (own decode device, frames stay on the GPU)",
                 tex->m_decoder->Description().c_str());
        return tex;
    }

    ~VideoTexture() {
#    if MURAL_SHARED_VIDEO
        const auto& dld = m_device->handle().Dispatch();
        const VkDevice dev = *m_device->handle();
        for (VkFence f : m_fences)
            if (f) (void)dld.vkWaitForFences(dev, 1, &f, VK_TRUE, 2'000'000'000ull);
#    endif
        // Stop the worker before its target memory is unmapped.
        m_decoder.reset();
        {
            const auto&    sdld = m_device->handle().Dispatch();
            const VkDevice sdev = *m_device->handle();
            for (VkBuffer b : m_shared_bufs) sdld.vkDestroyBuffer(sdev, b, nullptr);
            for (VkDeviceMemory mm : m_shared_mems) sdld.vkFreeMemory(sdev, mm, nullptr);
        }
        for (auto& buf : m_staging) buf.handle.UnMapMemory();
#    if MURAL_SHARED_VIDEO
        av_buffer_unref(&m_hwdev);
        for (VkFence f : m_fences)
            if (f) dld.vkDestroyFence(dev, f, nullptr);
        if (m_pool) dld.vkDestroyCommandPool(dev, m_pool, nullptr);
#    endif
    }

    const ImageSlotsRef& Slots() const { return m_slots; }

    void RecordUpdate(vvk::CommandBuffer& cmd, double t) {
        if (m_failed) return;
        bool      failed = m_decoder->Failed();
        int       slot   = failed ? -1 : m_decoder->Acquire(t);
        if (! failed && m_ready && slot < 0) return;
#    if MURAL_SHARED_VIDEO
        if (m_hwdev && slot >= 0) {
            if (SubmitGpuCopy(slot)) return;
            LOG_ERROR("video: GPU frame copy failed");
            failed = true;
            slot   = -1;
        }
#    endif

        const VkImageSubresourceRange range {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        };
        VkImageMemoryBarrier to_dst {
            .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext         = nullptr,
            .srcAccessMask = m_ready ? (VkAccessFlags)VK_ACCESS_SHADER_READ_BIT : 0u,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout =
                m_ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = *m_image.handle,
            .subresourceRange    = range,
        };
        cmd.PipelineBarrier(m_ready ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT,
                            0,
                            {},
                            {},
                            spanone { to_dst });

        if (slot >= 0 && ! m_shared_bufs.empty()) {
            // take the buffer over from the decode device
            VkBufferMemoryBarrier acq { .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                              .srcAccessMask       = 0,
                                              .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
                                              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
                                              .dstQueueFamilyIndex = m_device->graphics_queue().family_index,
                                              .buffer              = m_shared_bufs[(usize)slot],
                                              .offset              = 0,
                                              .size                = VK_WHOLE_SIZE };
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, {},
                                spanone { acq }, {});
            VkBufferImageCopy region {
                .bufferOffset      = 0,
                .bufferRowLength   = 0,
                .bufferImageHeight = 0,
                .imageSubresource  = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                .imageOffset       = { 0, 0, 0 },
                .imageExtent       = m_image.extent,
            };
            cmd.CopyBufferToImage(m_shared_bufs[(usize)slot], *m_image.handle,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, spanone { region });
            if (! m_logged_copy) {
                m_logged_copy = true;
                LOG_INFO("video: first frame shown from the decode device's buffer");
            }
        } else if (slot >= 0) {
            VkBufferImageCopy region {
                .bufferOffset      = 0,
                .bufferRowLength   = 0,
                .bufferImageHeight = 0,
                .imageSubresource  = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                .imageOffset       = { 0, 0, 0 },
                .imageExtent       = m_image.extent,
            };
            cmd.CopyBufferToImage(*m_staging[(usize)slot].handle,
                                  *m_image.handle,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  spanone { region });
        } else {
            // A failed decoder also clears any previously displayed frame.
            VkClearColorValue clear {};
            cmd.ClearColorImage(
                *m_image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, spanone { range });
        }

        VkImageMemoryBarrier to_read = to_dst;
        to_read.srcAccessMask        = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_read.dstAccessMask        = VK_ACCESS_SHADER_READ_BIT;
        to_read.oldLayout            = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_read.newLayout            = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0,
                            {},
                            {},
                            spanone { to_read });
        m_ready  = true;
        m_failed = failed;
        if (failed) {
            LOG_ERROR("video texture: decoding stopped; the layer is now transparent");
            VideoFatal();
        }
    }

private:
    VideoTexture() = default;

#    if MURAL_SHARED_VIDEO
    // Command buffers, fences and the chroma bounce buffer for copying decoded frames.
    bool InitGpuCopy(u32 slot_w, u32 slot_h) {
        const auto&    dld = m_device->handle().Dispatch();
        const VkDevice dev = *m_device->handle();
        m_slot_w           = slot_w;
        const VkCommandPoolCreateInfo pci {
            .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = m_device->graphics_queue().family_index,
        };
        if (dld.vkCreateCommandPool(dev, &pci, nullptr, &m_pool) != VK_SUCCESS) return false;
        const VkCommandBufferAllocateInfo ai {
            .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool        = m_pool,
            .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = (u32)m_cmds.size(),
        };
        if (dld.vkAllocateCommandBuffers(dev, &ai, m_cmds.data()) != VK_SUCCESS) return false;
        const VkFenceCreateInfo fci { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
                                      .flags = VK_FENCE_CREATE_SIGNALED_BIT };
        for (auto& f : m_fences)
            if (dld.vkCreateFence(dev, &fci, nullptr, &f) != VK_SUCCESS) return false;
        // interleaved chroma rows, device-local: plane 1 -> buffer -> rows below the luma
        const u32 luma_h = (u32)m_decoder->Height();
        const VkBufferCreateInfo bci {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size  = (VkDeviceSize)slot_w * (slot_h - luma_h),
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        VmaAllocationCreateInfo vma_info {};
        vma_info.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        if (vvk::CreateBuffer(m_device->vma_allocator(), bci, vma_info, m_chroma.handle) != VK_SUCCESS)
            return false;
        m_chroma.req_size = (std::size_t)bci.size;
        return true;
    }

    // Copies the NV12 frame in `slot` into the texture on the graphics queue, waiting for
    // and then signalling the frame's timeline semaphore as FFmpeg requires.
    bool SubmitGpuCopy(int slot) {
        auto* f = static_cast<AVFrame*>(m_decoder->SlotFrame(slot));
        if (! f || ! f->hw_frames_ctx || ! f->data[0]) return false;
        auto* hwfc = reinterpret_cast<AVHWFramesContext*>(f->hw_frames_ctx->data);
        auto* vkfc = static_cast<AVVulkanFramesContext*>(hwfc->hwctx);
        auto* vkf  = reinterpret_cast<AVVkFrame*>(f->data[0]);

        const auto&    dld = m_device->handle().Dispatch();
        const VkDevice dev = *m_device->handle();
        const usize    i   = m_ring++ % m_cmds.size();
        if (dld.vkWaitForFences(dev, 1, &m_fences[i], VK_TRUE, 2'000'000'000ull) != VK_SUCCESS)
            return false;
        VkCommandBuffer cb = m_cmds[i];
        const VkCommandBufferBeginInfo bi { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        if (dld.vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;

        const u32  w = (u32)m_decoder->Width(), h = (u32)m_decoder->Height();
        const u32  cw = (w + 1) / 2, ch = (h + 1) / 2;
        const bool multiplane = vkf->img[1] == VK_NULL_HANDLE;
        const u32  nimg       = multiplane ? 1u : 2u;

        vkfc->lock_frame(hwfc, vkf);

        std::array<VkImageMemoryBarrier, 3> pre {};
        for (u32 k = 0; k < nimg; k++)
            pre[k] = VkImageMemoryBarrier {
                .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .srcAccessMask       = VK_ACCESS_MEMORY_WRITE_BIT,
                .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
                .oldLayout           = vkf->layout[k],
                .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image               = vkf->img[k],
                .subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
            };
        pre[nimg] = VkImageMemoryBarrier {
            .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = m_ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = *m_image.handle,
            .subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        dld.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, nullptr, 0, nullptr, nimg + 1, pre.data());

        // luma: plane 0 straight into the top rows
        const VkImageCopy luma {
            .srcSubresource = { multiplane ? (VkImageAspectFlags)VK_IMAGE_ASPECT_PLANE_0_BIT
                                           : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .srcOffset      = { 0, 0, 0 },
            .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .dstOffset      = { 0, 0, 0 },
            .extent         = { w, h, 1 },
        };
        dld.vkCmdCopyImage(cb, vkf->img[0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *m_image.handle,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &luma);
        // chroma: two-channel plane 1 -> buffer -> one-channel rows below (same bytes)
        const VkBufferImageCopy uv_out {
            .bufferOffset      = 0,
            .bufferRowLength   = m_slot_w / 2,
            .bufferImageHeight = 0,
            .imageSubresource  = { multiplane ? (VkImageAspectFlags)VK_IMAGE_ASPECT_PLANE_1_BIT
                                              : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageOffset       = { 0, 0, 0 },
            .imageExtent       = { cw, ch, 1 },
        };
        dld.vkCmdCopyImageToBuffer(cb, vkf->img[multiplane ? 0 : 1],
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *m_chroma.handle, 1, &uv_out);
        const VkBufferMemoryBarrier bb {
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = *m_chroma.handle,
            .offset              = 0,
            .size                = VK_WHOLE_SIZE,
        };
        dld.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, nullptr, 1, &bb, 0, nullptr);
        const VkBufferImageCopy uv_in {
            .bufferOffset      = 0,
            .bufferRowLength   = m_slot_w,
            .bufferImageHeight = 0,
            .imageSubresource  = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageOffset       = { 0, (int32_t)h, 0 },
            .imageExtent       = { 2 * cw, ch, 1 },
        };
        dld.vkCmdCopyBufferToImage(cb, *m_chroma.handle, *m_image.handle,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &uv_in);

        const VkImageMemoryBarrier to_read {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask       = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = *m_image.handle,
            .subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        dld.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 0, 0, nullptr, 0, nullptr, 1, &to_read);
        if (dld.vkEndCommandBuffer(cb) != VK_SUCCESS) {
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
        const VkTimelineSemaphoreSubmitInfo tl {
            .sType                     = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
            .waitSemaphoreValueCount   = nimg,
            .pWaitSemaphoreValues      = wait_vals.data(),
            .signalSemaphoreValueCount = nimg,
            .pSignalSemaphoreValues    = sig_vals.data(),
        };
        const VkSubmitInfo si {
            .sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .pNext                = &tl,
            .waitSemaphoreCount   = nimg,
            .pWaitSemaphores      = sems.data(),
            .pWaitDstStageMask    = stages.data(),
            .commandBufferCount   = 1,
            .pCommandBuffers      = &cb,
            .signalSemaphoreCount = nimg,
            .pSignalSemaphores    = sems.data(),
        };
        VkResult res;
        {
            std::lock_guard<std::mutex> lk(m_device->queue_mutex());
            (void)dld.vkResetFences(dev, 1, &m_fences[i]);
            res = dld.vkQueueSubmit(*m_device->graphics_queue().handle, 1, &si, m_fences[i]);
        }
        if (res == VK_SUCCESS) {
            for (u32 k = 0; k < nimg; k++) {
                vkf->layout[k] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                vkf->access[k] = (VkAccessFlagBits2)VK_ACCESS_2_TRANSFER_READ_BIT;
                vkf->sem_value[k]++;
            }
            m_ready = true;
        }
        vkfc->unlock_frame(hwfc, vkf);
        if (! m_logged_copy) {
            m_logged_copy = true;
            LOG_INFO("video: first frame copied on the GPU (%s, %u image%s)",
                     res == VK_SUCCESS ? "ok" : "submit failed", nimg, nimg > 1 ? "s" : "");
        }
        return res == VK_SUCCESS;
    }

    const Device*                  m_device { nullptr };
    AVBufferRef*                   m_hwdev { nullptr };
    VkCommandPool                  m_pool { VK_NULL_HANDLE };
    std::array<VkCommandBuffer, 3> m_cmds {};
    std::array<VkFence, 3>         m_fences {};
    usize                          m_ring { 0 };
    u32                            m_slot_w { 0 };
    VmaBufferParameters            m_chroma;
#    else
    const Device* m_device { nullptr };
#    endif

    std::unique_ptr<video::VideoDecoder> m_decoder;
    bool                                 m_logged_copy { false };
    std::vector<VkBuffer>                m_shared_bufs; // Mural: Options::isolated
    std::vector<VkDeviceMemory>          m_shared_mems;
    VmaImageParameters                   m_image;
    std::vector<VmaBufferParameters>     m_staging;
    ImageSlotsRef                        m_slots;
    bool                                 m_ready { false };
    bool                                 m_failed { false };
};

#else

// Built without FFmpeg: no VideoTexture is ever created (Acquire() stores
// nullptr), so these are never called; they only satisfy the shared code.
class VideoTexture {
public:
    const ImageSlotsRef& Slots() const { return m_slots; }
    void                 RecordUpdate(vvk::CommandBuffer&, double) {}

private:
    ImageSlotsRef m_slots;
};

#endif

} // namespace wallpaper::vulkan

namespace wallpaper::vulkan
{
// Mural: album art, uploaded whenever the media watcher has a new picture
class MediaTexture : NoCopy, NoMove {
public:
    static std::unique_ptr<MediaTexture> Create(const Device& device, int kind,
                                                const TextureSample& sample) {
        std::unique_ptr<MediaTexture> tex(new MediaTexture());
        tex->m_kind = kind;
        const u32 n = (u32)media_art::kSize;
        const VkSamplerCreateInfo sampler_info {
            .sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .pNext                   = nullptr,
            .magFilter               = ToVkType(sample.magFilter),
            .minFilter               = ToVkType(sample.minFilter),
            .mipmapMode              = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU            = ToVkType(sample.wrapS),
            .addressModeV            = ToVkType(sample.wrapT),
            .addressModeW            = ToVkType(sample.wrapT),
            .anisotropyEnable        = false,
            .maxAnisotropy           = 1.0f,
            .compareEnable           = false,
            .compareOp               = VK_COMPARE_OP_NEVER,
            .minLod                  = 0.0f,
            .maxLod                  = 0.0f,
            .borderColor             = VK_BORDER_COLOR_INT_TRANSPARENT_BLACK,
            .unnormalizedCoordinates = false,
        };
        auto image = CreateImage(device, VkExtent3D { n, n, 1 }, 1, VK_FORMAT_R8G8B8A8_UNORM,
                                 sampler_info,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        if (! image) return nullptr;
        tex->m_image = std::move(*image);
        const VkBufferCreateInfo ci {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr,
            .size  = (VkDeviceSize)n * n * 4,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        };
        VmaAllocationCreateInfo vma_info {};
        vma_info.usage = VMA_MEMORY_USAGE_CPU_ONLY;
        void* mapped   = nullptr;
        if (vvk::CreateBuffer(device.vma_allocator(), ci, vma_info, tex->m_staging.handle) !=
                VK_SUCCESS ||
            tex->m_staging.handle.MapMemory(&mapped) != VK_SUCCESS || mapped == nullptr)
            return nullptr;
        tex->m_staging.req_size = (std::size_t)ci.size;
        tex->m_mapped           = static_cast<std::uint8_t*>(mapped);
        tex->m_slots.slots      = { ImageParameters(tex->m_image) };
        return tex;
    }
    ~MediaTexture() {
        if (m_mapped) m_staging.handle.UnMapMemory();
    }
    const ImageSlotsRef& Slots() const { return m_slots; }

    void RecordUpdate(vvk::CommandBuffer& cmd) {
        const int got = media_art::Take(m_kind, &m_seen, m_mapped);
        if (got == 0 && m_ready) return;
        const VkImageSubresourceRange range { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageMemoryBarrier to_dst {
            .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext         = nullptr,
            .srcAccessMask = m_ready ? (VkAccessFlags)VK_ACCESS_SHADER_READ_BIT : 0u,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout =
                m_ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = *m_image.handle,
            .subresourceRange    = range,
        };
        cmd.PipelineBarrier(m_ready ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, {}, {}, spanone { to_dst });
        if (got == 1) {
            VkBufferImageCopy region {
                .bufferOffset      = 0,
                .bufferRowLength   = 0,
                .bufferImageHeight = 0,
                .imageSubresource  = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                .imageOffset       = { 0, 0, 0 },
                .imageExtent       = m_image.extent,
            };
            cmd.CopyBufferToImage(*m_staging.handle, *m_image.handle,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, spanone { region });
        } else {
            VkClearColorValue clear {};
            cmd.ClearColorImage(*m_image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear,
                                spanone { range });
        }
        VkImageMemoryBarrier to_read = to_dst;
        to_read.srcAccessMask        = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_read.dstAccessMask        = VK_ACCESS_SHADER_READ_BIT;
        to_read.oldLayout            = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_read.newLayout            = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0, {}, {}, spanone { to_read });
        m_ready = true;
    }

private:
    MediaTexture() = default;
    int                 m_kind { 1 };
    std::uint64_t       m_seen { 0 };
    bool                m_ready { false };
    VmaImageParameters  m_image;
    VmaBufferParameters m_staging;
    std::uint8_t*       m_mapped { nullptr };
    ImageSlotsRef       m_slots;
};
} // namespace wallpaper::vulkan

VideoTextures::VideoTextures(const Device& device): m_device(device) {}
VideoTextures::~VideoTextures() = default;

bool VideoTextures::Empty() const { return m_textures.empty() && ! m_media[0] && ! m_media[1]; }

const ImageSlotsRef* VideoTextures::AcquireMedia(int kind, const TextureSample& sample) {
    if (kind < 1 || kind > 2) return nullptr;
    auto& slot = m_media[kind - 1];
    if (! slot) { slot = MediaTexture::Create(m_device, kind, sample); LOG_INFO("album art texture %d created", kind); }
    if (! slot) LOG_ERROR("album art texture could not be created");
    return slot ? &slot->Slots() : nullptr;
}

const ImageSlotsRef* VideoTextures::Acquire(const std::string& name, fs::VFS& vfs,
                                            const EmbeddedVideo& src, const TextureSample& sample) {
    if (auto it = m_textures.find(name); it != m_textures.end())
        return it->second ? &it->second->Slots() : nullptr;
#if WEKDE_HAVE_FFMPEG
    std::string err;
    auto        tex = VideoTexture::Create(m_device, vfs, src, sample, &err);
    if (! tex) {
        LOG_ERROR(
            "video texture \"%s\": %s; the layer stays transparent", name.c_str(), err.c_str());
        VideoFatal();
    }
#else
    (void)vfs;
    (void)src;
    (void)sample;
    (void)m_device;
    std::unique_ptr<VideoTexture> tex;
    LOG_INFO("video texture \"%s\": built without FFmpeg; the layer stays transparent",
             name.c_str());
#endif
    // Failures are remembered too, so a broken video is reported once per graph.
    auto& slot = m_textures[name];
    slot       = std::move(tex);
    return slot ? &slot->Slots() : nullptr;
}

void VideoTextures::RecordUpdates(vvk::CommandBuffer& cmd, double t) {
    for (auto& [name, tex] : m_textures)
        if (tex) tex->RecordUpdate(cmd, t);
    for (auto& m : m_media)
        if (m) m->RecordUpdate(cmd);
}

void VideoTextures::Clear() {
    m_textures.clear();
    m_media[0].reset();
    m_media[1].reset();
}
