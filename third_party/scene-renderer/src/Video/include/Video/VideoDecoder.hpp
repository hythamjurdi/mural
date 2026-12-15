#pragma once
#include "Core/Literals.hpp"
#include "Core/NoCopyMove.hpp"

#include <array>
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wallpaper
{
namespace fs
{
class IBinaryStream;
}

namespace video
{

// Decodes an embedded MP4/WebM (a Wallpaper Engine video texture) into RGBA
// frames on a worker thread, paced by the caller's clock.
//
// Lifecycle:
//   auto dec = VideoDecoder::Open(stream, offset, size, &err); // probe only
//   dec->Start({ slot pointers sized dec->Width() x dec->Height() x 4 });
//   per rendered frame: int slot = dec->Acquire(scene_time);
//   destroy: joins the worker thread.
//
// The decoder has no clock of its own. Frames are chosen by the time passed to
// Acquire(), so the video pauses, speeds up and restarts exactly with that
// clock (the scene time). It never decodes audio. It loops at the end of the
// stream. When the caller stops calling Acquire() (paused), the worker fills
// the free slots and then sleeps.
class VideoDecoder : NoCopy, NoMove {
public:
    // Mural: what the slots receive.
    struct Options {
        // false: RGBA, Width() x Height() x 4 bytes.
        // true: the picture as NV12 in one 8-bit plane of SlotWidth() x SlotHeight(): the
        // luma rows, then the interleaved chroma rows (the shader converts to RGB). A third of
        // the memory and no CPU colour conversion; used for video wallpapers.
        bool nv12 { false };
        // Decode on the GPU through Vulkan Video when the driver offers it (else software).
        bool hardware { false };
        // Mural: an AVBufferRef* (AV_HWDEVICE_TYPE_VULKAN) wrapping the renderer's own device.
        // Then frames stay on the GPU: start with StartGpu() and read them with SlotFrame().
        // Frames FFmpeg cannot decode on the GPU are uploaded to that device, so every slot
        // holds an NV12 Vulkan frame. Requires nv12. The decoder keeps its own reference.
        void* shared_device { nullptr };
        // Mural: decode on a Vulkan device of the decoder's own, on the GPU with this device
        // UUID (the renderer's), and copy each frame on that GPU into renderer-owned buffers
        // shared through opaque fds (StartShared). Every `renew_seconds` the decoder replaces
        // that device at a loop point: some drivers (NVIDIA's Vulkan Video) keep memory per
        // device that grows as video is decoded, and only give it back with the device.
        // Open() fails when this can't be set up (no Vulkan Video for the codec, video too large
        // for GPU decoders, no such device); the caller then uses shared_device instead.
        bool                        isolated { false };
        std::array<std::uint8_t, 16> device_uuid {};
        double                      renew_seconds { 1800.0 };
        // makes the decode device (an AVBufferRef*, owned by the caller of this function);
        // unset or returning null: FFmpeg makes one on the GPU with device_uuid
        std::function<void*()>      make_device;
    };
    // Mural: one renderer-owned GPU buffer for Options::isolated, SlotWidth() x SlotHeight()
    // bytes of NV12 (luma rows, then chroma rows). The decoder imports `fd` (a dup of it).
    struct SharedBuffer {
        int           fd { -1 };
        std::uint64_t alloc_size { 0 };
        std::uint32_t memory_type { 0 };
    };
    // Opens the container stored at [offset, offset + size) of `stream` and
    // checks that its first video stream can be decoded. Returns nullptr and
    // sets *err otherwise; nothing is started then.
    static std::unique_ptr<VideoDecoder> Open(std::shared_ptr<fs::IBinaryStream> stream, i64 offset,
                                              i64 size, std::string* err);
    static std::unique_ptr<VideoDecoder> Open(std::shared_ptr<fs::IBinaryStream> stream, i64 offset,
                                              i64 size, std::string* err, Options opts);
    ~VideoDecoder();

    i32         Width() const;
    i32         Height() const;
    // bytes per row and rows of one slot (NV12: even width, height + chroma rows)
    i32         SlotWidth() const;
    i32         SlotHeight() const;
    // BT.709 (else BT.601) and full-range (else limited) YUV, for the shader
    bool        Bt709() const;
    bool        FullRange() const;
    double      FrameRate() const;
    bool        Hardware() const; // decoding on the GPU
    std::string Description() const; // codec and size, for logs

    // Begins decoding into caller-owned RGBA buffers of Width() x Height() x 4
    // bytes each. At least two are needed: one being displayed, one being
    // filled. The buffers must outlive the decoder.
    bool Start(std::vector<std::uint8_t*> slots);
    // Mural: with Options::shared_device, decodes into `count` slots of GPU frames.
    bool StartGpu(int count);
    // Mural: with Options::isolated, decodes into these buffers (one per slot; at least two).
    // The caller copies slot buffers to its image after Acquire(), like Start() slots.
    bool StartShared(const std::vector<SharedBuffer>& buffers);
    bool Isolated() const;
    // The AVFrame* (format AV_PIX_FMT_VULKAN, sw_format NV12, Width() x Height()) held by a
    // slot returned by Acquire(); valid until a later Acquire() returns another slot.
    void* SlotFrame(int slot) const;

    // Picks the frame to display at clock time `t` (seconds; wraps at the end
    // of the video). Returns the slot index when it differs from the one
    // returned last, else -1. The returned slot is not written again until a
    // later Acquire() returns another one, so the caller may read it (or let
    // the GPU copy from it) until then.
    int Acquire(double t);

    // Stream time of the frame in `slot` (loop-adjusted); for tests and logs.
    double SlotTime(int slot) const;
    // Length of one loop in seconds, or 0 until the first loop has been decoded.
    double LoopLength() const;
    // True once the worker hit an unrecoverable error; the renderer clears its image.
    bool Failed() const;

private:
    VideoDecoder();
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace video
} // namespace wallpaper
