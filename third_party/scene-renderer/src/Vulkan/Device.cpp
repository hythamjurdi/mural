#include "Device.hpp"

#include "Utils/Logging.h"
#include "GraphicsPipeline.hpp"

#include <cstdlib>

using namespace wallpaper::vulkan;

namespace
{

void EnumateDeviceExts(const vvk::PhysicalDevice& gpu, wallpaper::Set<std::string>& set) {
    std::vector<VkExtensionProperties> properties;
    VVK_CHECK_VOID_RE(gpu.EnumerateDeviceExtensionProperties(properties));
    for (auto& ext : properties) {
        set.insert(ext.extensionName);
    }
}

} // namespace

bool Device::CheckGPU(vvk::PhysicalDevice gpu, std::span<const Extension> exts,
                      VkSurfaceKHR surface) {
    std::vector<VkDeviceQueueCreateInfo> queues;
    auto                                 props = gpu.GetQueueFamilyProperties();

    // check queue
    bool has_graphics_queue { false };
    bool has_present_queue { false };
    uint index { 0 };
    for (auto& prop : props) {
        if (prop.queueFlags & VK_QUEUE_GRAPHICS_BIT) has_graphics_queue = true;
        if (surface) {
            bool ok { false };
            VVK_CHECK(gpu.GetSurfaceSupportKHR(index, surface, ok));
            if (ok) has_present_queue = true;
        }
        index++;
    };
    if (! has_graphics_queue) return false;
    if (surface && ! has_present_queue) return false;

    // check exts
    Set<std::string> extensions;
    EnumateDeviceExts(gpu, extensions);
    for (auto& ext : exts) {
        if (ext.required) {
            if (! exists(extensions, ext.name)) return false;
        }
    }
    return true;
}

std::vector<VkDeviceQueueCreateInfo> Device::ChooseDeviceQueue(VkSurfaceKHR surface) {
    std::vector<VkDeviceQueueCreateInfo> queues;

    auto props = m_gpu.GetQueueFamilyProperties();

    std::vector<uint32_t> graphic_indexs, present_indexs;
    uint32_t              index = 0;
    for (auto& prop : props) {
        if (prop.queueFlags & VK_QUEUE_GRAPHICS_BIT) graphic_indexs.push_back(index);
        index++;
    };
    m_graphics_queue.family_index           = graphic_indexs.front();
    const static float defaultQueuePriority = 0.0f;
    {
        VkDeviceQueueCreateInfo info {
            .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = m_graphics_queue.family_index,
            .queueCount       = 1,
            .pQueuePriorities = &defaultQueuePriority,
        };
        queues.push_back(info);
    }
    m_present_queue.family_index = graphic_indexs.front();
    if (surface) {
        index = 0;
        for (auto& prop : props) {
            bool ok { false };
            VVK_CHECK(m_gpu.GetSurfaceSupportKHR(index, surface, ok))
            if (ok) present_indexs.push_back(index);
            index++;
        };
        if (present_indexs.empty()) {
            LOG_ERROR("not find present queue");
        } else if (graphic_indexs.front() != present_indexs.front()) {
            m_present_queue.family_index = present_indexs.front();
            VkDeviceQueueCreateInfo info {
                .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                .queueFamilyIndex = m_present_queue.family_index,
                .queueCount       = 1,
                .pQueuePriorities = &defaultQueuePriority,
            };
            queues.push_back(info);
        }
    }
    return queues;
}

bool Device::Create(Instance& inst, std::span<const Extension> exts, VkExtent2D extent,
                    Device& device, bool swapchain_readback) {
    device.dld      = vvk::DeviceDispatch { inst.inst().Dispatch() };
    device.m_gpu    = inst.gpu();
    device.m_limits = inst.gpu().GetProperties().limits;

    Set<std::string> tested_exts;
    {
        EnumateDeviceExts(inst.gpu(), device.m_extensions);
        for (auto& ext : exts) {
            bool ok = device.supportExt(ext.name);
            if (ok) tested_exts.insert(std::string(ext.name));
            if (ext.required && ! ok) {
                LOG_ERROR("required vulkan device extension \"%s\" is not supported",
                          ext.name.data());
                return false;
            }
        }
    }
    std::vector<const char*> tested_exts_c { tested_exts.size() };
    std::transform(
        tested_exts.begin(), tested_exts.end(), tested_exts_c.begin(), [](const auto& s) {
            return s.c_str();
        });
    bool rq_surface = ! inst.offscreen();
    auto queues     = device.ChooseDeviceQueue(*inst.surface());
    const bool video = device.PrepareVideoInterop(inst, tested_exts, queues);
    if (video) {
        tested_exts_c.clear();
        for (auto& e : tested_exts) tested_exts_c.push_back(e.c_str());
    }
    VVK_CHECK_BOOL_RE(vvk::Device::Create(device.m_device,
                                          *device.m_gpu,
                                          queues,
                                          tested_exts_c,
                                          video ? &device.m_video.features : nullptr,
                                          device.dld));
    if (device.m_video.available) {
        auto& v = device.m_video;
        v.inst_exts = inst.enabledExts();
        v.inst_ext_ptrs.clear();
        for (auto& e : v.inst_exts) v.inst_ext_ptrs.push_back(e.c_str());
        v.instance      = *inst.inst();
        v.get_proc_addr = inst.inst().Dispatch().vkGetInstanceProcAddr;
        if (! video)
            LOG_INFO("vulkan: video decodes on a device of its own (decode queue family %d)",
                     v.decode_family == UINT32_MAX ? -1 : (int)v.decode_family);
    }
    if (video) {
        auto& v = device.m_video;
        v.enabled = true;
        for (auto& e : tested_exts) v.dev_exts.push_back(e);
        for (auto& e : v.dev_exts) v.dev_ext_ptrs.push_back(e.c_str());
        LOG_INFO("vulkan: video decode %s (queue family %d)",
                 v.decode_family != UINT32_MAX ? "enabled on the renderer's device" : "interop test mode",
                 v.decode_family == UINT32_MAX ? -1 : (int)v.decode_family);
    }

    // VK_CHECK_RESULT_BOOL_RE(CreateDevice(inst, device.ChooseDeviceQueue(inst.surface()),
    // tested_exts_c, &device.m_device));

    device.m_graphics_queue.handle = device.m_device.GetQueue(device.m_graphics_queue.family_index);
    device.m_present_queue.handle  = device.m_device.GetQueue(device.m_present_queue.family_index);

    if (rq_surface) {
        if (! Swapchain::Create(
                device, *inst.surface(), extent, device.m_swapchain, swapchain_readback)) {
            LOG_ERROR("create swapchain failed");
            return false;
        }
    }
    {
        VkCommandPoolCreateInfo info { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
                                                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                       .queueFamilyIndex = device.m_graphics_queue.family_index };
        VVK_CHECK_BOOL_RE(device.m_device.CreateCommandPool(info, device.m_command_pool));
    }
    {
        VmaAllocatorCreateInfo allocatorInfo = {};
        allocatorInfo.vulkanApiVersion       = WP_VULKAN_VERSION;
        allocatorInfo.physicalDevice         = *device.m_gpu;
        allocatorInfo.device                 = *device.m_device;
        allocatorInfo.instance               = *inst.inst();
        // Mural: 32 MiB blocks (VMA's default is 256 MiB): a wallpaper reserved up to ~125 MiB of
        // video memory it never used; big render targets get their own allocation anyway.
        allocatorInfo.preferredLargeHeapBlockSize = 32ull * 1024 * 1024;
        VVK_CHECK_BOOL_RE(vvk::CreateVmaAllocator(allocatorInfo, device.m_allocator));
    }
    device.m_asset_cache = std::make_unique<AssetCache>(device);
    return true;
}

// Mural: adds the Vulkan Video decode queue, extensions and features FFmpeg needs.
bool Device::PrepareVideoInterop(Instance& inst, Set<std::string>& exts,
                                 std::vector<VkDeviceQueueCreateInfo>& queues) {
    if (std::getenv("MURAL_VIDEO_DECODE") == nullptr) return false;
    const bool test = std::getenv("MURAL_VIDEO_INTEROP_TEST") != nullptr;
    auto       skip = [](const char* why) {
        LOG_INFO("vulkan: video decode stays on its own device: %s", why);
        return false;
    };
    if (InstanceApiVersion() < VK_API_VERSION_1_3) return skip("instance below Vulkan 1.3");
    if (m_gpu.GetProperties().apiVersion < VK_API_VERSION_1_3) return skip("GPU below Vulkan 1.3");

    const auto& idld = inst.inst().Dispatch();
    auto features2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
        idld.vkGetInstanceProcAddr(*inst.inst(), "vkGetPhysicalDeviceFeatures2"));
    if (! features2) return skip("no vkGetPhysicalDeviceFeatures2");

    // decode queue family
    uint32_t decode_family = UINT32_MAX;
    {
        auto props = m_gpu.GetQueueFamilyProperties();
        for (uint32_t i = 0; i < props.size(); i++)
            if (props[i].queueFlags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) {
                decode_family = i;
                break;
            }
    }
    const bool codecs = supportExt("VK_KHR_video_decode_h264") ||
                        supportExt("VK_KHR_video_decode_h265") ||
                        supportExt("VK_KHR_video_decode_av1") ||
                        supportExt("VK_KHR_video_decode_vp9");
    const bool decode = decode_family != UINT32_MAX && supportExt("VK_KHR_video_queue") &&
                        supportExt("VK_KHR_video_decode_queue") && codecs;
    if (! decode && ! test) return skip("no Vulkan Video decode queue");

    auto& v    = m_video;
    v.features = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    v.f11      = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
    v.f12      = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    v.f13      = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    v.vm1      = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_1_FEATURES_KHR };
    const bool has_vm1 = decode && supportExt("VK_KHR_video_maintenance1");
    v.features.pNext = &v.f11;
    v.f11.pNext      = &v.f12;
    v.f12.pNext      = &v.f13;
    v.f13.pNext      = has_vm1 ? &v.vm1 : nullptr;
    features2(*m_gpu, &v.features);
    if (! v.f11.samplerYcbcrConversion || ! v.f12.timelineSemaphore || ! v.f13.synchronization2)
        return skip("missing timeline semaphores, synchronization2 or YCbCr support");

    // enable only what is needed
    const bool host_query_reset = v.f12.hostQueryReset;
    const bool vm1              = has_vm1 && v.vm1.videoMaintenance1;
    v.features.features = {};
    v.f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &v.f12,
              .samplerYcbcrConversion = VK_TRUE };
    v.f12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &v.f13,
              .hostQueryReset = host_query_reset, .timelineSemaphore = VK_TRUE };
    v.f13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
              .pNext = vm1 ? &v.vm1 : nullptr, .synchronization2 = VK_TRUE };
    v.vm1 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_1_FEATURES_KHR,
              .pNext = nullptr, .videoMaintenance1 = VK_TRUE };

    // Mural: a separate, minimal decode device (VideoTexture) gets these
    v.lean_exts.clear();
    if (decode) {
        for (const char* e : { "VK_KHR_video_queue", "VK_KHR_video_decode_queue",
                               "VK_KHR_video_decode_h264", "VK_KHR_video_decode_h265",
                               "VK_KHR_video_decode_av1", "VK_KHR_video_decode_vp9" })
            if (supportExt(e)) v.lean_exts.push_back(e);
        if (vm1) v.lean_exts.push_back("VK_KHR_video_maintenance1");
    }
    for (const char* e : { "VK_KHR_external_memory", "VK_KHR_external_memory_fd" })
        if (supportExt(e)) v.lean_exts.push_back(e);
    v.lean_ext_ptrs.clear();
    for (auto& e : v.lean_exts) v.lean_ext_ptrs.push_back(e.c_str());
    v.decode_family = decode ? decode_family : UINT32_MAX;
    v.available     = true;
    // decoding on the renderer's own device only when asked (MURAL_VIDEO_SHARED): a device with
    // video decoding grows driver memory that only goes away with the device
    if (std::getenv("MURAL_VIDEO_SHARED") == nullptr) return false;

    if (decode) {
        for (const char* e : { "VK_KHR_video_queue", "VK_KHR_video_decode_queue",
                               "VK_KHR_video_decode_h264", "VK_KHR_video_decode_h265",
                               "VK_KHR_video_decode_av1", "VK_KHR_video_decode_vp9" })
            if (supportExt(e)) exts.insert(e);
        if (vm1) exts.insert("VK_KHR_video_maintenance1");
        bool have = false;
        for (auto& q : queues)
            if (q.queueFamilyIndex == decode_family) have = true;
        if (! have) {
            const static float priority = 0.0f;
            queues.push_back(VkDeviceQueueCreateInfo {
                .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                .queueFamilyIndex = decode_family,
                .queueCount       = 1,
                .pQueuePriorities = &priority,
            });
        }
        v.decode_family = decode_family;
    }
    return true;
}

VkDeviceSize Device::GetUsage() const {
    // vmaGetHeapBudgets writes one VmaBudget per memory heap, so the destination
    // must be sized for every heap or it overruns the buffer.
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS] {};
    vmaGetHeapBudgets(*m_allocator, budgets);

    const VkPhysicalDeviceMemoryProperties mem = m_gpu.GetMemoryProperties().memoryProperties;
    VkDeviceSize                           usage { 0 };
    for (uint32_t i = 0; i < mem.memoryHeapCount; i++) {
        if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) usage += budgets[i].usage;
    }
    return usage;
}

void Device::Destroy() { VVK_CHECK(m_device.WaitIdle()); }

Device::Device(): m_asset_cache(std::make_unique<AssetCache>(*this)) {}
Device::~Device() {};

bool Device::supportExt(std::string_view name) const { return exists(m_extensions, name); }
