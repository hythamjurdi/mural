#pragma once
#include "Instance.hpp"
#include "Swapchain.hpp"
#include "vk_mem_alloc.h"
#include "Parameters.hpp"
#include "TextureCache.hpp"

#include <mutex>

namespace wallpaper
{
namespace vulkan
{

class PipelineParameters;

class Device : NoCopy, NoMove {
public:
    Device();
    ~Device();

    static bool Create(Instance&, std::span<const Extension> exts, VkExtent2D extent, Device&,
                       bool swapchain_readback = false);
    static bool CheckGPU(vvk::PhysicalDevice gpu, std::span<const Extension> exts,
                         VkSurfaceKHR surface);

    void Destroy();

    const auto& graphics_queue() const { return m_graphics_queue; }
    const auto& present_queue() const { return m_present_queue; }
    const auto& device() const { return m_device; }
    const auto& handle() const { return m_device; }
    const auto& gpu() const { return m_gpu; }
    const auto& limits() const { return m_limits; }
    const auto& vma_allocator() const { return *m_allocator; }
    const auto& cmd_pool() const { return m_command_pool; }
    const auto& swapchain() const { return m_swapchain; }

    bool supportExt(std::string_view) const;

    AssetCache& asset_cache() const { return *m_asset_cache; }

    // Serializes vkQueueSubmit/Present across the render threads that share this
    // device. Uncontended when the device is not shared.
    std::mutex& queue_mutex() const { return m_queue_mutex; }

    VkDeviceSize GetUsage() const;

    // Mural: video interop. With MURAL_VIDEO_DECODE set, the device is created with a Vulkan
    // Video decode queue and the features FFmpeg needs, so FFmpeg decodes on this device
    // (no second device) and frames are copied on the GPU. See VideoHwDevice.
    struct VideoInterop {
        bool                 enabled { false };   // decoding on the renderer's device (shared)
        // Mural: what a separate decode device on this GPU needs (MURAL_VIDEO_DECODE without
        // MURAL_VIDEO_SHARED leaves the renderer's own device without video decoding)
        bool                      available { false };
        std::vector<std::string>  lean_exts;
        std::vector<const char*>  lean_ext_ptrs;
        uint32_t             decode_family { UINT32_MAX }; // UINT32_MAX: none (test mode)
        VkInstance           instance { VK_NULL_HANDLE };
        PFN_vkGetInstanceProcAddr get_proc_addr { nullptr };
        std::vector<std::string>  inst_exts;
        std::vector<const char*>  inst_ext_ptrs;
        std::vector<std::string>  dev_exts;
        std::vector<const char*>  dev_ext_ptrs;
        VkPhysicalDeviceFeatures2                   features {};
        VkPhysicalDeviceVulkan11Features            f11 {};
        VkPhysicalDeviceVulkan12Features            f12 {};
        VkPhysicalDeviceVulkan13Features            f13 {};
        VkPhysicalDeviceVideoMaintenance1FeaturesKHR vm1 {};
    };
    const VideoInterop& video_interop() const { return m_video; }

private:
    std::vector<VkDeviceQueueCreateInfo> ChooseDeviceQueue(VkSurfaceKHR = {});

    vvk::DeviceDispatch     dld;
    vvk::Device             m_device;
    vvk::PhysicalDevice     m_gpu;
    vvk::VmaAllocatorHandle m_allocator;

    VkPhysicalDeviceLimits m_limits;
    Set<std::string>       m_extensions;

    Swapchain m_swapchain;

    vvk::CommandPool m_command_pool;

    QueueParameters m_graphics_queue;
    QueueParameters m_present_queue;

    std::unique_ptr<AssetCache> m_asset_cache;

    mutable std::mutex m_queue_mutex;

    VideoInterop m_video;
    bool         PrepareVideoInterop(Instance&, Set<std::string>& exts,
                                     std::vector<VkDeviceQueueCreateInfo>& queues);
};

} // namespace vulkan
} // namespace wallpaper
