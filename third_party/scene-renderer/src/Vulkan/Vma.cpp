#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

// ---- Mural: video memory accounting ----
#include "vvk/vma_wrapper.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
struct Tracked {
    const char* category;
    std::string detail;
};
std::mutex                                       g_track_mtx;
std::unordered_map<VmaAllocation, Tracked>       g_tracked;

const char* ImageCategory(const VkImageCreateInfo& ci) {
    if (ci.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) return "depth/shadow maps";
    if (ci.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) return "render targets";
    return "textures";
}
} // namespace

namespace vvk
{
void TrackAllocation(VmaAllocation a, const VkImageCreateInfo& ci) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%ux%u fmt %d, %u mip%s%s", ci.extent.width, ci.extent.height,
                  (int)ci.format, ci.mipLevels, ci.mipLevels == 1 ? "" : "s",
                  ci.arrayLayers > 1 ? ", layered" : "");
    std::lock_guard<std::mutex> lk(g_track_mtx);
    g_tracked[a] = Tracked { ImageCategory(ci), buf };
}

void TrackAllocation(VmaAllocation a, const VkBufferCreateInfo& ci, const VmaAllocationCreateInfo& vi) {
    const char* cat = "buffers";
    if (vi.usage == VMA_MEMORY_USAGE_CPU_ONLY || vi.usage == VMA_MEMORY_USAGE_CPU_TO_GPU)
        cat = "upload/staging buffers";
    else if (ci.usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
        cat = "geometry buffers";
    else if (ci.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)
        cat = "uniform buffers";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%llu bytes", (unsigned long long)ci.size);
    std::lock_guard<std::mutex> lk(g_track_mtx);
    g_tracked[a] = Tracked { cat, buf };
}

void UntrackAllocation(VmaAllocation a) {
    std::lock_guard<std::mutex> lk(g_track_mtx);
    g_tracked.erase(a);
}

std::string VramReport(VmaAllocator allocator) {
    const VkPhysicalDeviceMemoryProperties* props = nullptr;
    vmaGetMemoryProperties(allocator, &props);
    struct Cat {
        double bytes { 0 };
        int    count { 0 };
    };
    std::map<std::string, Cat>                      cats;
    std::vector<std::pair<VkDeviceSize, std::string>> big;
    {
        std::lock_guard<std::mutex> lk(g_track_mtx);
        for (const auto& [a, t] : g_tracked) {
            VmaAllocationInfo info {};
            vmaGetAllocationInfo(allocator, a, &info);
            if (info.memoryType >= props->memoryTypeCount) continue; // another allocator's
            if (! (props->memoryTypes[info.memoryType].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                continue;
            auto& c = cats[t.category];
            c.bytes += (double)info.size;
            c.count++;
            big.emplace_back(info.size, std::string(t.category) + " " + t.detail);
        }
    }
    VmaTotalStatistics stats {};
    vmaCalculateStatistics(allocator, &stats);
    double blocks = 0, used = 0;
    for (uint32_t h = 0; h < props->memoryHeapCount; h++)
        if (props->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            blocks += (double)stats.memoryHeap[h].statistics.blockBytes;
            used += (double)stats.memoryHeap[h].statistics.allocationBytes;
        }
    std::sort(big.begin(), big.end(), [](auto& x, auto& y) { return x.first > y.first; });
    std::string out;
    char        line[200];
    std::snprintf(line, sizeof(line), "VRAM (renderer allocations): %.1f MiB in use, %.1f MiB reserved from the driver",
                  used / 1048576.0, blocks / 1048576.0);
    out += line;
    for (const auto& [name, c] : cats) {
        std::snprintf(line, sizeof(line), "\n  %-24s %7.1f MiB  (%d)", name.c_str(), c.bytes / 1048576.0, c.count);
        out += line;
    }
    for (size_t i = 0; i < big.size() && i < 8; i++) {
        std::snprintf(line, sizeof(line), "\n  largest: %6.1f MiB  %s", big[i].first / 1048576.0, big[i].second.c_str());
        out += line;
    }
    return out;
}
} // namespace vvk
