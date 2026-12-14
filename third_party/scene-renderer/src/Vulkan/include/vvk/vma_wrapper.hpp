#pragma once

#include <cstddef>
#include <new>
#include <string>

#include "handle.hpp"
#include "vk_mem_alloc.h"
#include "vulkan_wrapper.hpp"

namespace vvk
{

struct VmaOwner {
    VmaAllocator      allocator {};
    VmaAllocation     allocation {};
    VmaAllocationInfo allocationInfo {};

    VmaOwner()  = default;
    ~VmaOwner() = default;

    VmaOwner(std::nullptr_t) {}
    VmaOwner& operator=(std::nullptr_t) {
        allocator      = {};
        allocation     = {};
        allocationInfo = {};
        return *this;
    }
};

// Mural: every image/buffer allocation is recorded with a category so the renderer can log
// where its video memory goes (VramReport, written to the renderer log after each scene load).
void        TrackAllocation(VmaAllocation, const VkImageCreateInfo&);
void        TrackAllocation(VmaAllocation, const VkBufferCreateInfo&, const VmaAllocationCreateInfo&);
void        UntrackAllocation(VmaAllocation);
std::string VramReport(VmaAllocator);

inline void Destroy(VmaAllocator allocator, int) { vmaDestroyAllocator(allocator); }

inline void Destroy(VmaOwner owner, VkBuffer handle, int) {
    UntrackAllocation(owner.allocation);
    vmaDestroyBuffer(owner.allocator, handle, owner.allocation);
}
inline void Destroy(VmaOwner owner, VkImage handle, int) {
    UntrackAllocation(owner.allocation);
    vmaDestroyImage(owner.allocator, handle, owner.allocation);
}

class VmaAllocatorHandle : NoCopy {
public:
    VmaAllocatorHandle() = default;
    VmaAllocatorHandle(VmaAllocator vma, int): m_allocator(vma) {};
    ~VmaAllocatorHandle() { Release(); }

    VmaAllocatorHandle(VmaAllocatorHandle&& o)
        : m_allocator(std::exchange(o.m_allocator, nullptr)) {};
    VmaAllocatorHandle& operator=(VmaAllocatorHandle&& o) noexcept {
        Release();
        m_allocator = std::exchange(o.m_allocator, nullptr);
        return *this;
    };

    const auto& operator*() const noexcept { return m_allocator; }

private:
    void Release() {
        if (m_allocator) Destroy(m_allocator, 0);
    }
    VmaAllocator m_allocator {};
};

class VmaBuffer : public Handle<VkBuffer, VmaOwner, int> {
    using Handle<VkBuffer, VmaOwner, int>::Handle;

public:
    VmaAllocation Allocation() const noexcept { return owner.allocation; }

    VkResult MapMemory(void** data) const {
        return vmaMapMemory(owner.allocator, owner.allocation, data);
    }

    void UnMapMemory() { vmaUnmapMemory(owner.allocator, owner.allocation); }
};

class VmaImage : public Handle<VkImage, VmaOwner, int> {
    using Handle<VkImage, VmaOwner, int>::Handle;

public:
    VmaAllocation Allocation() const noexcept { return owner.allocation; }

    VkResult MapMemory(void** data) const {
        return vmaMapMemory(owner.allocator, owner.allocation, data);
    }

    void UnMapMemory() { vmaUnmapMemory(owner.allocator, owner.allocation); }
};

constexpr inline int empty_int { 0 };

inline VkResult CreateVmaAllocator(const VmaAllocatorCreateInfo& ci,
                                   VmaAllocatorHandle&           allocator_h) noexcept {
    VmaAllocator object;

    auto res = vmaCreateAllocator(&ci, &object);
    if (res == VK_SUCCESS) allocator_h = VmaAllocatorHandle(object, 0);
    return res;
}

inline VkResult CreateBuffer(const VmaAllocator& vma_allocator, const VkBufferCreateInfo& ci,
                             const VmaAllocationCreateInfo& vma_info, VmaBuffer& buffer) noexcept {
    VkBuffer object;
    VmaOwner owner;
    owner.allocator = vma_allocator;

    auto res = vmaCreateBuffer(
        vma_allocator, &ci, &vma_info, &object, &owner.allocation, &owner.allocationInfo);
    if (res == VK_SUCCESS) {
        TrackAllocation(owner.allocation, ci, vma_info);
        buffer = VmaBuffer(object, owner, empty_int);
    }
    return res;
}

inline VkResult CreateImage(const VmaAllocator& vma_allocator, const VkImageCreateInfo& ci,
                            const VmaAllocationCreateInfo& vma_info, VmaImage& vma_img) noexcept {
    VkImage  object;
    VmaOwner owner;
    owner.allocator = vma_allocator;

    auto res = vmaCreateImage(
        vma_allocator, &ci, &vma_info, &object, &owner.allocation, &owner.allocationInfo);
    if (res == VK_SUCCESS) {
        TrackAllocation(owner.allocation, ci);
        vma_img = VmaImage(object, owner, empty_int);
    }
    return res;
}

} // namespace vvk
