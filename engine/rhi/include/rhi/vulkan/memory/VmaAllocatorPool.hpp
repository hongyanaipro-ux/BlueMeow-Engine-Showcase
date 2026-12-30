#pragma once

#include "rhi/vulkan/loader/VulkanLoader.hpp"

#ifndef VMA_STATIC_VULKAN_FUNCTIONS
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#endif
#ifndef VMA_DYNAMIC_VULKAN_FUNCTIONS
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#endif
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4324 4505)
#endif
#include <vk_mem_alloc.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <atomic>
#include <cstdint>
#include <string>

namespace bluemeow::Rhi::Vulkan {

enum class VmaPoolKind : uint8_t {
    Persistent = 0,
    Streaming = 1,
    TransientAlias = 2
};

struct VmaPoolConfig {
    VkDeviceSize streaming_budget_bytes{512ull * 1024ull * 1024ull}; // 512 MiB default for 4 GB RAM profiles
    VkDeviceSize transient_block_bytes{64ull * 1024ull * 1024ull};  // 64 MiB dedicated alias block
    bool support_lazily_allocated{false};
};

struct AllocatedImage {
    VkImage image{VK_NULL_HANDLE};
    VmaAllocation allocation{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    VkDeviceSize size_bytes{0};
    VkDeviceSize alias_offset{0};
    bool is_aliased{false};
    VmaPoolKind pool_kind{VmaPoolKind::Persistent};
};

struct AllocatedBuffer {
    VkBuffer buffer{VK_NULL_HANDLE};
    VmaAllocation allocation{VK_NULL_HANDLE};
    VkDeviceSize size_bytes{0};
    VkDeviceSize alias_offset{0};
    bool is_aliased{false};
    bool streaming_accounted{false};
    VmaPoolKind pool_kind{VmaPoolKind::Persistent};
};

/// @brief Manages VMA allocator + three isolated pools:
///        PersistentPool, StreamingPool (capped), and TransientAliasPool (for memory aliasing).
class VmaAllocatorPool {
public:
    VmaAllocatorPool() = default;
    ~VmaAllocatorPool();

    VmaAllocatorPool(const VmaAllocatorPool&) = delete;
    VmaAllocatorPool& operator=(const VmaAllocatorPool&) = delete;

    [[nodiscard]] bool Initialize(const VulkanLoader& loader, const VmaPoolConfig& config = {});
    void Shutdown();

    [[nodiscard]] bool CreateImage(VmaPoolKind pool,
                                   const VkImageCreateInfo& img_ci,
                                   AllocatedImage& out_img);
    void DestroyImage(AllocatedImage& img);

    [[nodiscard]] bool CreateBuffer(VmaPoolKind pool,
                                    const VkBufferCreateInfo& buf_ci,
                                    VmaMemoryUsage usage,
                                    AllocatedBuffer& out_buf);
    void DestroyBuffer(AllocatedBuffer& buf);

    /// @brief Allocates a dedicated VkDeviceMemory-backed VmaAllocation block in TransientAliasPool
    ///        of `total_bytes`, then binds aliased images at explicit byte offsets via vmaCreateAliasingImage.
    [[nodiscard]] VmaAllocation AllocateTransientBackingBlock(VkDeviceSize total_bytes, uint32_t memory_type_bits,
                                                              VkDeviceSize alignment = 65536);
    void FreeTransientBackingBlock(VmaAllocation& block);

    [[nodiscard]] bool CreateAliasedImage(VmaAllocation backing_block,
                                          VkDeviceSize offset_in_block,
                                          const VkImageCreateInfo& img_ci,
                                          AllocatedImage& out_img);

    [[nodiscard]] bool CreateAliasedBuffer(VmaAllocation backing_block,
                                           VkDeviceSize offset_in_block,
                                           const VkBufferCreateInfo& buf_ci,
                                           AllocatedBuffer& out_buf);

    [[nodiscard]] VmaAllocator GetAllocator() const noexcept { return allocator_; }
    [[nodiscard]] VkDeviceSize GetStreamingUsedBytes() const noexcept { return streaming_used_bytes_.load(std::memory_order_relaxed); }
    [[nodiscard]] VkDeviceSize GetStreamingCapBytes() const noexcept { return config_.streaming_budget_bytes; }
    [[nodiscard]] bool HasLazilyAllocatedMemory() const noexcept { return has_lazily_allocated_; }

private:
    [[nodiscard]] VmaPool GetPoolHandle(VmaPoolKind kind) const noexcept;

    VkDevice device_{VK_NULL_HANDLE};
    VmaAllocator allocator_{VK_NULL_HANDLE};
    VmaPool persistent_pool_{VK_NULL_HANDLE};
    VmaPool streaming_pool_{VK_NULL_HANDLE};
    VmaPool transient_pool_{VK_NULL_HANDLE};
    uint32_t transient_pool_memory_type_index_{0};
    VmaPoolConfig config_{};
    std::atomic<VkDeviceSize> streaming_used_bytes_{0};
    bool has_lazily_allocated_{false};
};

} // namespace bluemeow::Rhi::Vulkan
