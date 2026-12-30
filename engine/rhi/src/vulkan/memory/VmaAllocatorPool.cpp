#ifndef VMA_IMPLEMENTATION
#define VMA_IMPLEMENTATION
#endif
#include "rhi/vulkan/memory/VmaAllocatorPool.hpp"

#include <cstdio>
#include <limits>

namespace bluemeow::Rhi::Vulkan {

VmaAllocatorPool::~VmaAllocatorPool() {
    Shutdown();
}

bool VmaAllocatorPool::Initialize(const VulkanLoader& loader, const VmaPoolConfig& config) {
    if (allocator_ != VK_NULL_HANDLE) {
        return true;
    }
    device_ = loader.GetDevice();
    if (device_ == VK_NULL_HANDLE || loader.GetInstance() == VK_NULL_HANDLE ||
        loader.GetPhysicalDevice() == VK_NULL_HANDLE) {
        return false;
    }
    config_ = config;

    // Check if physical device supports LAZILY_ALLOCATED_BIT (typical on mobile TBDR)
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(loader.GetPhysicalDevice(), &mem_props);
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if (mem_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) {
            has_lazily_allocated_ = true;
            break;
        }
    }

    VmaVulkanFunctions vma_funcs{};
    vma_funcs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    vma_funcs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo alloc_ci{};
    alloc_ci.vulkanApiVersion = loader.GetCapabilities().api_version;
    alloc_ci.physicalDevice = loader.GetPhysicalDevice();
    alloc_ci.device = device_;
    alloc_ci.instance = loader.GetInstance();
    alloc_ci.pVulkanFunctions = &vma_funcs;

    if (vmaCreateAllocator(&alloc_ci, &allocator_) != VK_SUCCESS) {
        std::fprintf(stderr, "[VmaAllocatorPool] vmaCreateAllocator failed.\n");
        return false;
    }

    // Create PersistentPool
    {
        VmaAllocationCreateInfo sample_ai{};
        sample_ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        uint32_t mem_type_idx = 0;
        VkBufferCreateInfo dummy_buf{};
        dummy_buf.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        dummy_buf.size = 4096;
        dummy_buf.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        if (vmaFindMemoryTypeIndexForBufferInfo(allocator_, &dummy_buf, &sample_ai, &mem_type_idx) == VK_SUCCESS) {
            VmaPoolCreateInfo pool_ci{};
            pool_ci.memoryTypeIndex = mem_type_idx;
            pool_ci.blockSize = 32ull * 1024ull * 1024ull;
            if (vmaCreatePool(allocator_, &pool_ci, &persistent_pool_) != VK_SUCCESS) {
                std::fprintf(stderr, "[VmaAllocatorPool] vmaCreatePool(persistent) failed.\n");
                Shutdown();
                return false;
            }

            if (config_.streaming_budget_bytes > 0) {
                pool_ci.blockSize = 32ull * 1024ull * 1024ull;
                const VkDeviceSize blocks =
                    (config_.streaming_budget_bytes / pool_ci.blockSize) +
                    ((config_.streaming_budget_bytes % pool_ci.blockSize) != 0 ? 1ull : 0ull);
                const VkDeviceSize max_sz = static_cast<VkDeviceSize>(std::numeric_limits<size_t>::max());
                pool_ci.maxBlockCount = static_cast<size_t>(blocks > max_sz ? max_sz : blocks);
                if (vmaCreatePool(allocator_, &pool_ci, &streaming_pool_) != VK_SUCCESS) {
                    std::fprintf(stderr, "[VmaAllocatorPool] vmaCreatePool(streaming) failed.\n");
                    Shutdown();
                    return false;
                }
            }

        } else {
            std::fprintf(stderr, "[VmaAllocatorPool] vmaFindMemoryTypeIndexForBufferInfo failed.\n");
            Shutdown();
            return false;
        }
    }

    return true;
}

void VmaAllocatorPool::Shutdown() {
    if (transient_pool_ != VK_NULL_HANDLE) {
        vmaDestroyPool(allocator_, transient_pool_);
        transient_pool_ = VK_NULL_HANDLE;
    }
    transient_pool_memory_type_index_ = 0;
    if (streaming_pool_ != VK_NULL_HANDLE) {
        vmaDestroyPool(allocator_, streaming_pool_);
        streaming_pool_ = VK_NULL_HANDLE;
    }
    if (persistent_pool_ != VK_NULL_HANDLE) {
        vmaDestroyPool(allocator_, persistent_pool_);
        persistent_pool_ = VK_NULL_HANDLE;
    }
    if (allocator_ != VK_NULL_HANDLE) {
        vmaDestroyAllocator(allocator_);
        allocator_ = VK_NULL_HANDLE;
    }
    device_ = VK_NULL_HANDLE;
    has_lazily_allocated_ = false;
    streaming_used_bytes_.store(0, std::memory_order_relaxed);
}

VmaPool VmaAllocatorPool::GetPoolHandle(VmaPoolKind kind) const noexcept {
    switch (kind) {
    case VmaPoolKind::Persistent: return persistent_pool_;
    case VmaPoolKind::Streaming: return streaming_pool_;
    case VmaPoolKind::TransientAlias: return transient_pool_;
    }
    return VK_NULL_HANDLE;
}

bool VmaAllocatorPool::CreateImage(VmaPoolKind pool,
                                   const VkImageCreateInfo& img_ci,
                                   AllocatedImage& out_img) {
    if (allocator_ == VK_NULL_HANDLE) {
        return false;
    }
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    ai.pool = GetPoolHandle(pool);
    VmaAllocationInfo alloc_info{};
    if (vmaCreateImage(allocator_, &img_ci, &ai, &out_img.image, &out_img.allocation, &alloc_info) != VK_SUCCESS) {
        return false;
    }
    out_img.size_bytes = alloc_info.size;
    out_img.alias_offset = 0;
    out_img.is_aliased = false;
    out_img.pool_kind = pool;
    if (pool == VmaPoolKind::Streaming) {
        VkDeviceSize cur = streaming_used_bytes_.load(std::memory_order_relaxed);
        for (;;) {
            if (alloc_info.size > config_.streaming_budget_bytes ||
                cur > config_.streaming_budget_bytes - alloc_info.size) {
                vmaDestroyImage(allocator_, out_img.image, out_img.allocation);
                out_img = {};
                return false;
            }
            if (streaming_used_bytes_.compare_exchange_weak(
                    cur, cur + alloc_info.size, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                break;
            }
        }
    }
    return true;
}

void VmaAllocatorPool::DestroyImage(AllocatedImage& img) {
    if (img.view != VK_NULL_HANDLE && device_ != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, img.view, nullptr);
        img.view = VK_NULL_HANDLE;
    }
    bool was_live = false;
    if (img.is_aliased) {
        if (img.image != VK_NULL_HANDLE && device_ != VK_NULL_HANDLE) {
            vkDestroyImage(device_, img.image, nullptr);
            was_live = true;
        }
        img.image = VK_NULL_HANDLE;
        img.allocation = VK_NULL_HANDLE;
    } else if (img.image != VK_NULL_HANDLE && allocator_ != VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, img.image, img.allocation);
        img.image = VK_NULL_HANDLE;
        img.allocation = VK_NULL_HANDLE;
        was_live = true;
    }
    if (was_live && !img.is_aliased && img.pool_kind == VmaPoolKind::Streaming && img.size_bytes > 0) {
        VkDeviceSize cur = streaming_used_bytes_.load(std::memory_order_relaxed);
        while (cur > 0) {
            const VkDeviceSize next = (cur > img.size_bytes) ? (cur - img.size_bytes) : 0;
            if (streaming_used_bytes_.compare_exchange_weak(
                    cur, next, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                break;
            }
        }
    }
    img.size_bytes = 0;
    img.alias_offset = 0;
    img.is_aliased = false;
    img.pool_kind = VmaPoolKind::Persistent;
}

bool VmaAllocatorPool::CreateBuffer(VmaPoolKind pool,
                                    const VkBufferCreateInfo& buf_ci,
                                    VmaMemoryUsage usage,
                                    AllocatedBuffer& out_buf) {
    if (allocator_ == VK_NULL_HANDLE) {
        return false;
    }
    VmaAllocationCreateInfo ai{};
    ai.usage = usage;
    ai.pool = (usage == VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE) ? GetPoolHandle(pool) : VK_NULL_HANDLE;
    VmaAllocationInfo alloc_info{};
    if (vmaCreateBuffer(allocator_, &buf_ci, &ai, &out_buf.buffer, &out_buf.allocation, &alloc_info) != VK_SUCCESS) {
        return false;
    }
    out_buf.size_bytes = alloc_info.size;
    out_buf.alias_offset = 0;
    out_buf.is_aliased = false;
    out_buf.streaming_accounted = false;
    out_buf.pool_kind = pool;
    if (pool == VmaPoolKind::Streaming && usage == VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE) {
        VkDeviceSize cur = streaming_used_bytes_.load(std::memory_order_relaxed);
        for (;;) {
            if (alloc_info.size > config_.streaming_budget_bytes ||
                cur > config_.streaming_budget_bytes - alloc_info.size) {
                vmaDestroyBuffer(allocator_, out_buf.buffer, out_buf.allocation);
                out_buf = {};
                return false;
            }
            if (streaming_used_bytes_.compare_exchange_weak(
                    cur, cur + alloc_info.size, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                break;
            }
        }
        out_buf.streaming_accounted = true;
    }
    return true;
}

void VmaAllocatorPool::DestroyBuffer(AllocatedBuffer& buf) {
    bool was_live = false;
    if (buf.is_aliased) {
        if (buf.buffer != VK_NULL_HANDLE && device_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, buf.buffer, nullptr);
            was_live = true;
        }
        buf.buffer = VK_NULL_HANDLE;
        buf.allocation = VK_NULL_HANDLE;
    } else if (buf.buffer != VK_NULL_HANDLE && allocator_ != VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, buf.buffer, buf.allocation);
        buf.buffer = VK_NULL_HANDLE;
        buf.allocation = VK_NULL_HANDLE;
        was_live = true;
    }
    if (was_live && buf.streaming_accounted && buf.size_bytes > 0) {
        VkDeviceSize cur = streaming_used_bytes_.load(std::memory_order_relaxed);
        while (cur > 0) {
            const VkDeviceSize next = (cur > buf.size_bytes) ? (cur - buf.size_bytes) : 0;
            if (streaming_used_bytes_.compare_exchange_weak(
                    cur, next, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                break;
            }
        }
    }
    buf.size_bytes = 0;
    buf.alias_offset = 0;
    buf.is_aliased = false;
    buf.streaming_accounted = false;
    buf.pool_kind = VmaPoolKind::Persistent;
}

VmaAllocation VmaAllocatorPool::AllocateTransientBackingBlock(VkDeviceSize total_bytes,
                                                              uint32_t memory_type_bits,
                                                              VkDeviceSize alignment) {
    if (allocator_ == VK_NULL_HANDLE || total_bytes == 0 || memory_type_bits == 0) {
        return VK_NULL_HANDLE;
    }
    if (transient_pool_ == VK_NULL_HANDLE) {
        // The pool's memory type must come from the images that will alias it,
        // not from an unrelated probe buffer, or allocation can fail.
        uint32_t type_idx = 0;
        while (type_idx < 32 && (memory_type_bits & (1u << type_idx)) == 0) {
            ++type_idx;
        }
        if (type_idx >= 32) {
            return VK_NULL_HANDLE;
        }
        VmaPoolCreateInfo pool_ci{};
        pool_ci.memoryTypeIndex = type_idx;
        pool_ci.flags = VMA_POOL_CREATE_IGNORE_BUFFER_IMAGE_GRANULARITY_BIT;
        pool_ci.blockSize = config_.transient_block_bytes;
        if (vmaCreatePool(allocator_, &pool_ci, &transient_pool_) != VK_SUCCESS) {
            std::fprintf(stderr, "[VmaAllocatorPool] vmaCreatePool(transient) failed.\n");
            return VK_NULL_HANDLE;
        }
        transient_pool_memory_type_index_ = type_idx;
    }
    VkMemoryRequirements mem_reqs{};
    mem_reqs.size = total_bytes;
    mem_reqs.alignment = alignment < 65536 ? 65536 : alignment;
    mem_reqs.memoryTypeBits = memory_type_bits;

    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    ai.flags = VMA_ALLOCATION_CREATE_CAN_ALIAS_BIT;
    // A pool has a single memory type; when the requested types do not include
    // it, let VMA pick a suitable type instead of failing the allocation.
    ai.pool = (memory_type_bits & (1u << transient_pool_memory_type_index_)) != 0 ? transient_pool_
                                                                                 : VK_NULL_HANDLE;

    VmaAllocation block = VK_NULL_HANDLE;
    if (vmaAllocateMemory(allocator_, &mem_reqs, &ai, &block, nullptr) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return block;
}

void VmaAllocatorPool::FreeTransientBackingBlock(VmaAllocation& block) {
    if (block != VK_NULL_HANDLE && allocator_ != VK_NULL_HANDLE) {
        vmaFreeMemory(allocator_, block);
        block = VK_NULL_HANDLE;
    }
}

bool VmaAllocatorPool::CreateAliasedImage(VmaAllocation backing_block,
                                          VkDeviceSize offset_in_block,
                                          const VkImageCreateInfo& img_ci,
                                          AllocatedImage& out_img) {
    out_img = {};
    if (allocator_ == VK_NULL_HANDLE || backing_block == VK_NULL_HANDLE) {
        return false;
    }
    VmaAllocationInfo block_info{};
    vmaGetAllocationInfo(allocator_, backing_block, &block_info);
    if (offset_in_block >= block_info.size) {
        return false;
    }
    VkImage image = VK_NULL_HANDLE;
    if (vkCreateImage(device_, &img_ci, nullptr, &image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, image, &req);
    vkDestroyImage(device_, image, nullptr);
    if ((req.alignment > 0 && (offset_in_block % req.alignment) != 0) ||
        req.size > block_info.size - offset_in_block) {
        return false;
    }
    if (vmaCreateAliasingImage2(allocator_, backing_block, offset_in_block, &img_ci, &out_img.image) != VK_SUCCESS) {
        out_img = {};
        return false;
    }
    out_img.allocation = backing_block;
    out_img.size_bytes = req.size;
    out_img.alias_offset = offset_in_block;
    out_img.is_aliased = true;
    out_img.pool_kind = VmaPoolKind::TransientAlias;
    return true;
}

bool VmaAllocatorPool::CreateAliasedBuffer(VmaAllocation backing_block,
                                           VkDeviceSize offset_in_block,
                                           const VkBufferCreateInfo& buf_ci,
                                           AllocatedBuffer& out_buf) {
    out_buf = {};
    if (allocator_ == VK_NULL_HANDLE || backing_block == VK_NULL_HANDLE) {
        return false;
    }
    VmaAllocationInfo block_info{};
    vmaGetAllocationInfo(allocator_, backing_block, &block_info);
    if (offset_in_block >= block_info.size) {
        return false;
    }
    VkBuffer buffer = VK_NULL_HANDLE;
    if (vkCreateBuffer(device_, &buf_ci, nullptr, &buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, buffer, &req);
    vkDestroyBuffer(device_, buffer, nullptr);
    if ((req.alignment > 0 && (offset_in_block % req.alignment) != 0) ||
        req.size > block_info.size - offset_in_block) {
        return false;
    }
    if (vmaCreateAliasingBuffer2(allocator_, backing_block, offset_in_block, &buf_ci, &out_buf.buffer) != VK_SUCCESS) {
        out_buf = {};
        return false;
    }
    out_buf.allocation = backing_block;
    out_buf.size_bytes = req.size;
    out_buf.alias_offset = offset_in_block;
    out_buf.is_aliased = true;
    return true;
}

} // namespace bluemeow::Rhi::Vulkan
