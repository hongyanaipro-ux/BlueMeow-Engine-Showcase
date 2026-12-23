#pragma once

#include "rhi/vulkan/backend/IRenderBackend.hpp"
#include "rhi/vulkan/loader/VulkanLoader.hpp"
#include "rhi/vulkan/memory/VmaAllocatorPool.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bluemeow::Rhi::RenderGraph {

enum class ResourceUsage : uint8_t {
    Undefined = 0,
    ColorWrite,
    ShaderSampledRead,
    InputAttachmentRead,
    ComputeStorageWrite,
    ComputeStorageRead,
    TransferSrc,
    TransferDst,
    Present
};

struct RgTextureHandle {
    uint32_t id{UINT32_MAX};
    [[nodiscard]] bool IsValid() const noexcept { return id != UINT32_MAX; }
    bool operator==(const RgTextureHandle&) const noexcept = default;
};

struct RgTextureDesc {
    std::string name;
    VkExtent2D extent{1280, 720};
    VkFormat format{VK_FORMAT_R16G16B16A16_SFLOAT};
    uint32_t mip_levels{1};
    VkImageUsageFlags extra_usage{0};
};

struct RgPassEdge {
    RgTextureHandle texture{};
    ResourceUsage usage{ResourceUsage::Undefined};
};

struct RgAliasingEntry {
    std::string resource_name;
    uint32_t first_pass{0};
    uint32_t last_pass{0};
    VkDeviceSize offset_bytes{0};
    VkDeviceSize size_bytes{0};
    bool is_transient_tile_local{false};
};

struct RgCompileStats {
    uint32_t total_passes{0};
    uint32_t active_passes{0};
    uint32_t culled_passes{0};
    VkDeviceSize unaliased_transient_bytes{0};
    VkDeviceSize aliased_transient_bytes{0};
    double reduction_percent{0.0};
    std::vector<RgAliasingEntry> aliasing_map;
};

class RenderGraphContext {
public:
    RenderGraphContext(const std::vector<Vulkan::AllocatedImage>& textures,
                       const std::vector<VkImage>& imported_images,
                       const std::vector<VkImageView>& imported_views) noexcept
        : textures_(textures), imported_images_(imported_images), imported_views_(imported_views) {}

    [[nodiscard]] VkImage GetImage(RgTextureHandle h) const noexcept;
    [[nodiscard]] VkImageView GetImageView(RgTextureHandle h) const noexcept;

private:
    const std::vector<Vulkan::AllocatedImage>& textures_;
    const std::vector<VkImage>& imported_images_;
    const std::vector<VkImageView>& imported_views_;
};

/// @brief DAG-based frame Render Graph with dead-pass culling, batched vkCmdPipelineBarrier2
///        synthesis, and VMA transient memory aliasing.
class RenderGraph {
public:
    using ExecuteFn = std::function<void(VkCommandBuffer cmd, const RenderGraphContext& ctx)>;

    RenderGraph() = default;
    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    void Reset();

    [[nodiscard]] RgTextureHandle CreateTransientTexture(const RgTextureDesc& desc);
    // initial_usage must describe the image's actual current layout: the first
    // synthesized barrier transitions from it, and Undefined would discard the
    // imported image's contents.
    [[nodiscard]] RgTextureHandle ImportExternalTexture(const std::string& name,
                                                        VkImage image,
                                                        VkImageView view,
                                                        VkFormat format,
                                                        VkExtent2D extent,
                                                        ResourceUsage initial_usage);

    void MarkOutput(RgTextureHandle texture);

    uint32_t AddPass(const std::string& name,
                     std::vector<RgPassEdge> reads,
                     std::vector<RgPassEdge> writes,
                     ExecuteFn execute_fn);

    [[nodiscard]] bool Compile(const Vulkan::VulkanLoader& loader,
                               Vulkan::VmaAllocatorPool& vma_pool,
                               const Vulkan::IRenderBackend* backend = nullptr);

    void Execute(VkCommandBuffer cmd);
    void ReleaseTransientResources(Vulkan::VmaAllocatorPool& vma_pool);

    [[nodiscard]] const RgCompileStats& GetStats() const noexcept { return stats_; }
    [[nodiscard]] std::string DumpExecutionPlanAndAliasingMap() const;
    [[nodiscard]] VkImage GetTextureImage(RgTextureHandle h) const noexcept;
    [[nodiscard]] VkImageView GetTextureView(RgTextureHandle h) const noexcept;

private:
    struct TextureNode {
        RgTextureDesc desc;
        bool is_external{false};
        VkImage external_image{VK_NULL_HANDLE};
        VkImageView external_view{VK_NULL_HANDLE};
        ResourceUsage initial_usage{ResourceUsage::Undefined};

        uint32_t producer_pass{UINT32_MAX};
        uint32_t first_pass{UINT32_MAX};
        uint32_t last_pass{0};
        VkDeviceSize size_bytes{0};
        VkDeviceSize alignment{64};
        uint32_t memory_type_bits{0};
        VkDeviceSize alias_offset{0};
        bool used_in_active_pass{false};
        bool tile_local_transient{false};
    };

    struct PassNode {
        std::string name;
        std::vector<RgPassEdge> reads;
        std::vector<RgPassEdge> writes;
        ExecuteFn execute_fn;
        bool culled{false};
        uint32_t active_order{0};
        std::vector<VkImageMemoryBarrier2> entry_barriers;
        std::vector<VkMemoryBarrier2> alias_barriers;
    };

    std::vector<TextureNode> texture_nodes_;
    std::vector<PassNode> pass_nodes_;
    std::vector<RgTextureHandle> output_targets_;

    VmaAllocation transient_backing_block_{VK_NULL_HANDLE};
    Vulkan::VmaAllocatorPool* owner_pool_{nullptr};
    std::vector<Vulkan::AllocatedImage> allocated_textures_;
    std::vector<VkImage> imported_images_;
    std::vector<VkImageView> imported_views_;
    RgCompileStats stats_{};
    VkDevice device_{VK_NULL_HANDLE};
};

} // namespace bluemeow::Rhi::RenderGraph
