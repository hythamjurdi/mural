#pragma once
#include "Core/NoCopyMove.hpp"
#include "Vulkan/StagingBuffer.hpp"
#include "Vulkan/TextureCache.hpp"
#include <memory>
#include <vector>
#include <unordered_map>

namespace wallpaper
{
namespace vulkan
{

class VideoTextures;

// Mural: static vertex/index data that several passes draw (every copy of a model, a layer's
// effect passes) is uploaded once and shared, keyed by the CPU data it came from.
struct SharedStaticBuffers {
    struct Entry {
        StagingBufferRef ref;
        u32              users { 0 };
    };
    std::unordered_map<const void*, Entry> map;
};

struct RenderingResources {
    vvk::CommandBuffer command;

    vvk::Semaphore              sem_swap_wait_image;
    std::vector<vvk::Semaphore> sem_swap_finish;
    vvk::Fence                  fence_frame;

    StagingBuffer* vertex_buf;
    StagingBuffer* dyn_buf;

    // Per-screen render-target pool and this screen's asset-cache token.
    TextureCache* rt_pool { nullptr };
    ScreenToken   screen_token { 0 };

    // This screen's live video textures.
    VideoTextures* videos { nullptr };

    // Mural: counts drawn frames (the shared depth buffer is cleared once per frame)
    u64 frame_index { 0 };

    SharedStaticBuffers* shared_bufs { nullptr };
};
} // namespace vulkan
} // namespace wallpaper
