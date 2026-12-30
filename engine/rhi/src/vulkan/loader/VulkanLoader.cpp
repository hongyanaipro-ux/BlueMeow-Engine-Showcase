#include "rhi/vulkan/loader/VulkanLoader.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace bluemeow::Rhi::Vulkan {

namespace {

bool HasExtension(std::span<const VkExtensionProperties> exts, const char* name) noexcept {
    for (const auto& ext : exts) {
        if (std::strcmp(ext.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessengerCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT* callback_data,
    void* user_data) {
    (void)type;
    if (!callback_data || !callback_data->pMessage) {
        return VK_FALSE;
    }
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        auto* loader = static_cast<VulkanLoader*>(user_data);
        if (loader) {
            loader->RecordValidationMessage(callback_data->pMessage);
        }
        std::fprintf(stderr, "[VulkanValidation] %s\n", callback_data->pMessage);
    }
    return VK_FALSE;
}

} // namespace

VulkanLoader::~VulkanLoader() {
    Shutdown();
}

bool VulkanLoader::InitializeInstance(const LoaderConfig& config) {
    if (instance_ != VK_NULL_HANDLE) {
        return true;
    }

    if (volkInitialize() != VK_SUCCESS) {
        std::fprintf(stderr, "[VulkanLoader] volkInitialize() failed (no Vulkan ICD found).\n");
        return false;
    }
    volk_initialized_ = true;

    uint32_t loader_version = volkGetInstanceVersion();
    const uint32_t target_api = (loader_version >= VK_API_VERSION_1_4) ? VK_API_VERSION_1_4
                              : (loader_version >= VK_API_VERSION_1_3) ? VK_API_VERSION_1_3
                              : (loader_version >= VK_API_VERSION_1_2) ? VK_API_VERSION_1_2
                                                                       : VK_API_VERSION_1_1;

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = config.app_name ? config.app_name : "BlueMeow";
    app_info.applicationVersion = config.app_version;
    app_info.pEngineName = "BlueMeowRHI";
    app_info.engineVersion = VK_MAKE_VERSION(2, 0, 0);
    app_info.apiVersion = target_api;

    uint32_t ext_count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> avail_exts(ext_count);
    if (ext_count > 0) {
        vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, avail_exts.data());
    }

    std::vector<const char*> enabled_exts;
    if (!config.headless_no_surface && HasExtension(avail_exts, VK_KHR_SURFACE_EXTENSION_NAME)) {
        enabled_exts.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef VK_USE_PLATFORM_WIN32_KHR
        if (HasExtension(avail_exts, VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
            enabled_exts.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
        }
#elif defined(VK_USE_PLATFORM_ANDROID_KHR)
        if (HasExtension(avail_exts, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
            enabled_exts.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
        }
#endif
    }

    std::vector<const char*> enabled_layers;
    bool use_debug_utils = false;
    bool use_validation_features = false;
    if (config.enable_validation) {
        uint32_t layer_count = 0;
        vkEnumerateInstanceLayerProperties(&layer_count, nullptr);
        std::vector<VkLayerProperties> layers(layer_count);
        if (layer_count > 0) {
            vkEnumerateInstanceLayerProperties(&layer_count, layers.data());
        }
        for (const auto& l : layers) {
            if (std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                enabled_layers.push_back("VK_LAYER_KHRONOS_validation");
                validation_active_ = true;
                break;
            }
        }
        if (validation_active_ && HasExtension(avail_exts, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            enabled_exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            use_debug_utils = true;
        }
        if (validation_active_ && config.enable_sync_validation &&
            HasExtension(avail_exts, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME)) {
            enabled_exts.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
            use_validation_features = true;
        }
    }

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app_info;
    ci.enabledExtensionCount = static_cast<uint32_t>(enabled_exts.size());
    ci.ppEnabledExtensionNames = enabled_exts.empty() ? nullptr : enabled_exts.data();
    ci.enabledLayerCount = static_cast<uint32_t>(enabled_layers.size());
    ci.ppEnabledLayerNames = enabled_layers.empty() ? nullptr : enabled_layers.data();

    VkValidationFeaturesEXT val_features{};
    VkValidationFeatureEnableEXT sync_enable = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    if (use_validation_features) {
        val_features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
        val_features.enabledValidationFeatureCount = 1;
        val_features.pEnabledValidationFeatures = &sync_enable;
        ci.pNext = &val_features;
    }

    if (vkCreateInstance(&ci, nullptr, &instance_) != VK_SUCCESS) {
        std::fprintf(stderr, "[VulkanLoader] vkCreateInstance failed.\n");
        return false;
    }

    volkLoadInstance(instance_);

    if (use_debug_utils && vkCreateDebugUtilsMessengerEXT) {
        VkDebugUtilsMessengerCreateInfoEXT dbg_ci{};
        dbg_ci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        dbg_ci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        dbg_ci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dbg_ci.pfnUserCallback = DebugMessengerCallback;
        dbg_ci.pUserData = this;
        vkCreateDebugUtilsMessengerEXT(instance_, &dbg_ci, nullptr, &debug_messenger_);
    }

    return true;
}

DeviceCapabilities VulkanLoader::ProbePhysicalDevice(VkPhysicalDevice phys) const {
    DeviceCapabilities caps{};
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    VkPhysicalDeviceDescriptorBufferPropertiesEXT desc_buf_props{};
    desc_buf_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT;

    uint32_t ext_count = 0;
    vkEnumerateDeviceExtensionProperties(phys, nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> exts(ext_count);
    if (ext_count > 0) {
        vkEnumerateDeviceExtensionProperties(phys, nullptr, &ext_count, exts.data());
    }

    const bool ext_desc_buf = HasExtension(exts, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
    if (ext_desc_buf) {
        props2.pNext = &desc_buf_props;
    }
    vkGetPhysicalDeviceProperties2(phys, &props2);

    caps.api_version = props2.properties.apiVersion;
    caps.vendor_id = props2.properties.vendorID;
    caps.device_id = props2.properties.deviceID;
    caps.device_type = props2.properties.deviceType;

    // Baseline capabilities (core in 1.2/1.3 or extension on 1.1+)
    caps.has_timeline_semaphore = (caps.api_version >= VK_API_VERSION_1_2) ||
                                  HasExtension(exts, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    caps.has_dynamic_rendering = (caps.api_version >= VK_API_VERSION_1_3) ||
                                 HasExtension(exts, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    caps.has_synchronization2 = (caps.api_version >= VK_API_VERSION_1_3) ||
                                HasExtension(exts, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);

    // Tier-1 IMR
    caps.has_descriptor_buffer = ext_desc_buf;
    caps.has_mesh_shader = HasExtension(exts, VK_EXT_MESH_SHADER_EXTENSION_NAME);
    caps.has_draw_indirect_count = (caps.api_version >= VK_API_VERSION_1_2) ||
                                   HasExtension(exts, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);

    if (ext_desc_buf) {
        caps.descriptor_buffer_offset_alignment = std::max<VkDeviceSize>(1, desc_buf_props.descriptorBufferOffsetAlignment);
        caps.sampled_image_descriptor_size = desc_buf_props.sampledImageDescriptorSize;
        caps.storage_image_descriptor_size = desc_buf_props.storageImageDescriptorSize;
        caps.uniform_buffer_descriptor_size = desc_buf_props.uniformBufferDescriptorSize;
        caps.storage_buffer_descriptor_size = desc_buf_props.storageBufferDescriptorSize;
    }

    // Tier-2 TBDR
    caps.has_dynamic_rendering_local_read = (caps.api_version >= VK_API_VERSION_1_4) ||
                                            HasExtension(exts, VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME);
    caps.has_descriptor_indexing = (caps.api_version >= VK_API_VERSION_1_2) ||
                                   HasExtension(exts, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);

    return caps;
}

bool VulkanLoader::InitializeDevice(VkSurfaceKHR surface,
                                    const DeviceCapabilities* forced_caps_override) {
    if (device_ != VK_NULL_HANDLE) {
        return true;
    }
    if (instance_ == VK_NULL_HANDLE) {
        return false;
    }

    uint32_t gpu_count = 0;
    vkEnumeratePhysicalDevices(instance_, &gpu_count, nullptr);
    if (gpu_count == 0) {
        std::fprintf(stderr, "[VulkanLoader] No Vulkan physical devices found.\n");
        return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpu_count);
    vkEnumeratePhysicalDevices(instance_, &gpu_count, gpus.data());

    VkPhysicalDevice chosen_gpu = VK_NULL_HANDLE;
    DeviceCapabilities chosen_caps{};
    for (VkPhysicalDevice gpu : gpus) {
        DeviceCapabilities probed = ProbePhysicalDevice(gpu);
        if (!probed.MeetsBaseline()) {
            continue;
        }
        if (chosen_gpu == VK_NULL_HANDLE ||
            (probed.device_type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
             chosen_caps.device_type != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)) {
            chosen_gpu = gpu;
            chosen_caps = probed;
        }
    }

    if (chosen_gpu == VK_NULL_HANDLE) {
        std::fprintf(stderr, "[VulkanLoader] No GPU meets Vulkan 1.1 + baseline extension requirements.\n");
        return false;
    }

    physical_device_ = chosen_gpu;
    caps_ = forced_caps_override ? *forced_caps_override : chosen_caps;
    selected_tier_ = caps_.SelectOptimalTier();

    // Find graphics and compute queue families
    uint32_t qf_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &qf_count, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qf_count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical_device_, &qf_count, qfs.data());

    graphics_family_ = UINT32_MAX;
    compute_family_ = UINT32_MAX;
    for (uint32_t i = 0; i < qf_count; ++i) {
        if ((qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && graphics_family_ == UINT32_MAX) {
            if (surface != VK_NULL_HANDLE) {
                VkBool32 present_supported = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(physical_device_, i, surface, &present_supported);
                if (!present_supported) {
                    continue;
                }
            }
            graphics_family_ = i;
        }
        if ((qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && !(qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            compute_family_ = i;
        }
    }
    if (graphics_family_ == UINT32_MAX) {
        return false;
    }
    if (compute_family_ == UINT32_MAX) {
        compute_family_ = graphics_family_;
    }

    float priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> queue_cis;
    VkDeviceQueueCreateInfo gfx_qci{};
    gfx_qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    gfx_qci.queueFamilyIndex = graphics_family_;
    gfx_qci.queueCount = 1;
    gfx_qci.pQueuePriorities = &priority;
    queue_cis.push_back(gfx_qci);

    if (compute_family_ != graphics_family_) {
        VkDeviceQueueCreateInfo cmp_qci{};
        cmp_qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        cmp_qci.queueFamilyIndex = compute_family_;
        cmp_qci.queueCount = 1;
        cmp_qci.pQueuePriorities = &priority;
        queue_cis.push_back(cmp_qci);
    }

    uint32_t dev_ext_count = 0;
    vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &dev_ext_count, nullptr);
    std::vector<VkExtensionProperties> dev_exts(dev_ext_count);
    if (dev_ext_count > 0) {
        vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &dev_ext_count, dev_exts.data());
    }

    std::vector<const char*> enabled_dev_exts;
    if (surface != VK_NULL_HANDLE && HasExtension(dev_exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        enabled_dev_exts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    if (caps_.api_version < VK_API_VERSION_1_2) {
        if (HasExtension(dev_exts, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME)) {
            enabled_dev_exts.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
        }
        if (caps_.has_descriptor_indexing && HasExtension(dev_exts, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME)) {
            enabled_dev_exts.push_back(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
        }
        if (caps_.has_draw_indirect_count && HasExtension(dev_exts, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) {
            enabled_dev_exts.push_back(VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
        }
    }
    if (caps_.api_version < VK_API_VERSION_1_3) {
        if (HasExtension(dev_exts, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
            enabled_dev_exts.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
        }
        if (HasExtension(dev_exts, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME)) {
            enabled_dev_exts.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
        }
    }
    if (caps_.has_descriptor_buffer && HasExtension(dev_exts, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME)) {
        enabled_dev_exts.push_back(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
    }
    if (caps_.has_dynamic_rendering_local_read && caps_.api_version < VK_API_VERSION_1_4 &&
        HasExtension(dev_exts, VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME)) {
        enabled_dev_exts.push_back(VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME);
    }
    if (HasExtension(dev_exts, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) {
        enabled_dev_exts.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
    }

    // Build pNext feature chain (core structs only on devices reporting the core version,
    // KHR variants on older devices that enabled the matching extensions)
    const bool core_1_2 = caps_.api_version >= VK_API_VERSION_1_2;
    const bool core_1_3 = caps_.api_version >= VK_API_VERSION_1_3;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    void** next_ptr = &features2.pNext;

    VkPhysicalDeviceShaderDrawParametersFeatures draw_params_feat{};
    if (core_1_2) {
        draw_params_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
        draw_params_feat.shaderDrawParameters = VK_TRUE;
        *next_ptr = &draw_params_feat;
        next_ptr = &draw_params_feat.pNext;
    }

    VkPhysicalDeviceTimelineSemaphoreFeatures timeline_feat{};
    VkPhysicalDeviceTimelineSemaphoreFeaturesKHR timeline_feat_khr{};
    if (core_1_2) {
        timeline_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
        timeline_feat.timelineSemaphore = VK_TRUE;
        *next_ptr = &timeline_feat;
        next_ptr = &timeline_feat.pNext;
    } else if (caps_.has_timeline_semaphore) {
        timeline_feat_khr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES_KHR;
        timeline_feat_khr.timelineSemaphore = VK_TRUE;
        *next_ptr = &timeline_feat_khr;
        next_ptr = &timeline_feat_khr.pNext;
    }

    VkPhysicalDeviceDynamicRenderingFeatures dyn_render_feat{};
    VkPhysicalDeviceDynamicRenderingFeaturesKHR dyn_render_feat_khr{};
    if (core_1_3) {
        dyn_render_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
        dyn_render_feat.dynamicRendering = VK_TRUE;
        *next_ptr = &dyn_render_feat;
        next_ptr = &dyn_render_feat.pNext;
    } else if (caps_.has_dynamic_rendering) {
        dyn_render_feat_khr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
        dyn_render_feat_khr.dynamicRendering = VK_TRUE;
        *next_ptr = &dyn_render_feat_khr;
        next_ptr = &dyn_render_feat_khr.pNext;
    }

    VkPhysicalDeviceSynchronization2Features sync2_feat{};
    VkPhysicalDeviceSynchronization2FeaturesKHR sync2_feat_khr{};
    if (core_1_3) {
        sync2_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
        sync2_feat.synchronization2 = VK_TRUE;
        *next_ptr = &sync2_feat;
        next_ptr = &sync2_feat.pNext;
    } else if (caps_.has_synchronization2) {
        sync2_feat_khr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
        sync2_feat_khr.synchronization2 = VK_TRUE;
        *next_ptr = &sync2_feat_khr;
        next_ptr = &sync2_feat_khr.pNext;
    }

    VkPhysicalDeviceDescriptorBufferFeaturesEXT desc_buf_feat{};
    if (caps_.has_descriptor_buffer && HasExtension(dev_exts, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME)) {
        desc_buf_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT;
        desc_buf_feat.descriptorBuffer = VK_TRUE;
        *next_ptr = &desc_buf_feat;
        next_ptr = &desc_buf_feat.pNext;
    }

    VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR local_read_feat{};
    if (caps_.has_dynamic_rendering_local_read &&
        (caps_.api_version >= VK_API_VERSION_1_4 ||
         HasExtension(dev_exts, VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME))) {
        local_read_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR;
        local_read_feat.dynamicRenderingLocalRead = VK_TRUE;
        *next_ptr = &local_read_feat;
        next_ptr = &local_read_feat.pNext;
    }

    // Optional features must be queried instead of assumed from the API version,
    // otherwise vkCreateDevice fails with VK_ERROR_FEATURE_NOT_PRESENT on devices
    // that do not implement them.
    vkGetPhysicalDeviceFeatures2(physical_device_, &features2);
    features2.features = {};

    if (desc_buf_feat.sType != 0) {
        const VkBool32 descriptor_buffer = desc_buf_feat.descriptorBuffer;
        desc_buf_feat = VkPhysicalDeviceDescriptorBufferFeaturesEXT{};
        desc_buf_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT;
        desc_buf_feat.descriptorBuffer = descriptor_buffer;
    }

    if (!forced_caps_override) {
        caps_.has_timeline_semaphore =
            timeline_feat.timelineSemaphore == VK_TRUE || timeline_feat_khr.timelineSemaphore == VK_TRUE;
        caps_.has_dynamic_rendering =
            dyn_render_feat.dynamicRendering == VK_TRUE || dyn_render_feat_khr.dynamicRendering == VK_TRUE;
        caps_.has_synchronization2 =
            sync2_feat.synchronization2 == VK_TRUE || sync2_feat_khr.synchronization2 == VK_TRUE;
        caps_.has_descriptor_buffer = desc_buf_feat.descriptorBuffer == VK_TRUE;
        caps_.has_dynamic_rendering_local_read = local_read_feat.dynamicRenderingLocalRead == VK_TRUE;
        selected_tier_ = caps_.SelectOptimalTier();
    }

    if (!forced_caps_override && !caps_.MeetsBaseline()) {
        std::fprintf(stderr, "[VulkanLoader] Selected GPU does not support the required features.\n");
        return false;
    }

    VkDeviceCreateInfo dev_ci{};
    dev_ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dev_ci.pNext = &features2;
    dev_ci.queueCreateInfoCount = static_cast<uint32_t>(queue_cis.size());
    dev_ci.pQueueCreateInfos = queue_cis.data();
    dev_ci.enabledExtensionCount = static_cast<uint32_t>(enabled_dev_exts.size());
    dev_ci.ppEnabledExtensionNames = enabled_dev_exts.empty() ? nullptr : enabled_dev_exts.data();

    if (vkCreateDevice(physical_device_, &dev_ci, nullptr, &device_) != VK_SUCCESS) {
        std::fprintf(stderr, "[VulkanLoader] vkCreateDevice failed.\n");
        return false;
    }

    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, graphics_family_, 0, &graphics_queue_);
    vkGetDeviceQueue(device_, compute_family_, 0, &compute_queue_);
    return true;
}

void VulkanLoader::Shutdown() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (debug_messenger_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE && vkDestroyDebugUtilsMessengerEXT) {
        vkDestroyDebugUtilsMessengerEXT(instance_, debug_messenger_, nullptr);
        debug_messenger_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    physical_device_ = VK_NULL_HANDLE;
    graphics_queue_ = VK_NULL_HANDLE;
    compute_queue_ = VK_NULL_HANDLE;
    graphics_family_ = UINT32_MAX;
    compute_family_ = UINT32_MAX;
    caps_ = {};
    selected_tier_ = RenderPathTier::MobileTBDR;
    validation_active_ = false;
    volk_initialized_ = false;
}

} // namespace bluemeow::Rhi::Vulkan
