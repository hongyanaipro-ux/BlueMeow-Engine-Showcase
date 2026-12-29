#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bluemeow::Rhi::Vulkan {

enum class RenderPathTier : uint8_t {
    DesktopIMR = 0,
    MobileTBDR = 1
};

/// @brief Probed (or mock-overridden) Vulkan 1.1+ instance/device capabilities.
struct DeviceCapabilities {
    uint32_t api_version{VK_API_VERSION_1_1};
    uint32_t vendor_id{0};
    uint32_t device_id{0};
    VkPhysicalDeviceType device_type{VK_PHYSICAL_DEVICE_TYPE_OTHER};

    // Baseline required extensions (for Vulkan 1.1 floor; core in 1.2/1.3)
    bool has_dynamic_rendering{false};       // VK_KHR_dynamic_rendering / core 1.3
    bool has_synchronization2{false};        // VK_KHR_synchronization2 / core 1.3
    bool has_timeline_semaphore{false};      // VK_KHR_timeline_semaphore / core 1.2

    // Tier-1 IMR (Desktop) extensions
    bool has_descriptor_buffer{false};       // VK_EXT_descriptor_buffer
    bool has_mesh_shader{false};             // VK_EXT_mesh_shader (optional)
    bool has_draw_indirect_count{false};     // VK_KHR_draw_indirect_count / core 1.2

    // Tier-2 TBDR (Mobile / Fallback) extensions
    bool has_dynamic_rendering_local_read{false}; // VK_KHR_dynamic_rendering_local_read / core 1.4
    bool has_descriptor_indexing{false};     // VK_EXT_descriptor_indexing / core 1.2

    // Descriptor buffer properties (populated when has_descriptor_buffer == true)
    VkDeviceSize descriptor_buffer_offset_alignment{64};
    VkDeviceSize sampled_image_descriptor_size{32};
    VkDeviceSize storage_image_descriptor_size{32};
    VkDeviceSize uniform_buffer_descriptor_size{32};
    VkDeviceSize storage_buffer_descriptor_size{32};

    [[nodiscard]] bool MeetsBaseline() const noexcept {
        return api_version >= VK_API_VERSION_1_1 &&
               has_dynamic_rendering &&
               has_synchronization2 &&
               has_timeline_semaphore;
    }

    [[nodiscard]] bool SupportsDesktopIMR() const noexcept {
        return MeetsBaseline() &&
               has_descriptor_buffer &&
               has_draw_indirect_count &&
               device_type != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    }

    [[nodiscard]] RenderPathTier SelectOptimalTier() const noexcept {
        if (SupportsDesktopIMR() && device_type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            return RenderPathTier::DesktopIMR;
        }
        return RenderPathTier::MobileTBDR;
    }
};

struct LoaderConfig {
    const char* app_name{"BlueMeow"};
    uint32_t app_version{VK_MAKE_VERSION(2, 0, 0)};
    bool enable_validation{false};
    bool enable_sync_validation{false};
    bool headless_no_surface{false};
    std::span<const DeviceCapabilities> mock_caps_override{};
};

/// @brief Dynamic Vulkan entry point loader powered by volk (zero static vulkan-1/libvulkan link).
class VulkanLoader {
public:
    VulkanLoader() = default;
    ~VulkanLoader();

    VulkanLoader(const VulkanLoader&) = delete;
    VulkanLoader& operator=(const VulkanLoader&) = delete;

    [[nodiscard]] bool InitializeInstance(const LoaderConfig& config);
    [[nodiscard]] bool InitializeDevice(VkSurfaceKHR surface = VK_NULL_HANDLE,
                                        const DeviceCapabilities* forced_caps_override = nullptr);
    void Shutdown();

    [[nodiscard]] VkInstance GetInstance() const noexcept { return instance_; }
    [[nodiscard]] VkPhysicalDevice GetPhysicalDevice() const noexcept { return physical_device_; }
    [[nodiscard]] VkDevice GetDevice() const noexcept { return device_; }
    [[nodiscard]] VkQueue GetGraphicsQueue() const noexcept { return graphics_queue_; }
    [[nodiscard]] VkQueue GetComputeQueue() const noexcept { return compute_queue_; }
    [[nodiscard]] uint32_t GetGraphicsQueueFamily() const noexcept { return graphics_family_; }
    [[nodiscard]] uint32_t GetComputeQueueFamily() const noexcept { return compute_family_; }
    [[nodiscard]] const DeviceCapabilities& GetCapabilities() const noexcept { return caps_; }
    [[nodiscard]] RenderPathTier GetSelectedTier() const noexcept { return selected_tier_; }
    [[nodiscard]] bool IsValidationActive() const noexcept { return validation_active_; }
    [[nodiscard]] std::vector<std::string> GetValidationMessages() const {
        std::lock_guard<std::mutex> lock(validation_mutex_);
        return validation_messages_;
    }
    void ClearValidationMessages() noexcept {
        std::lock_guard<std::mutex> lock(validation_mutex_);
        validation_messages_.clear();
    }
    void RecordValidationMessage(const char* msg) {
        if (!msg) return;
        std::lock_guard<std::mutex> lock(validation_mutex_);
        if (validation_messages_.size() >= kMaxValidationMessages) return;
        validation_messages_.emplace_back(msg);
    }

private:
    static constexpr size_t kMaxValidationMessages = 1000;

    [[nodiscard]] DeviceCapabilities ProbePhysicalDevice(VkPhysicalDevice phys) const;

    VkInstance instance_{VK_NULL_HANDLE};
    VkDebugUtilsMessengerEXT debug_messenger_{VK_NULL_HANDLE};
    VkPhysicalDevice physical_device_{VK_NULL_HANDLE};
    VkDevice device_{VK_NULL_HANDLE};
    VkQueue graphics_queue_{VK_NULL_HANDLE};
    VkQueue compute_queue_{VK_NULL_HANDLE};
    uint32_t graphics_family_{UINT32_MAX};
    uint32_t compute_family_{UINT32_MAX};

    DeviceCapabilities caps_{};
    RenderPathTier selected_tier_{RenderPathTier::MobileTBDR};
    bool volk_initialized_{false};
    bool validation_active_{false};
    mutable std::mutex validation_mutex_;
    std::vector<std::string> validation_messages_;
};

} // namespace bluemeow::Rhi::Vulkan
