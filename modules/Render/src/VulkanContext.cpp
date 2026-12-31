/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
/// @file VulkanContext.cpp
///
/// There is no Vulkan SDK assumed to be installed (driver runtime only), so this
/// uses vulkan.hpp's dynamic dispatcher instead of linking a static loader import
/// lib — mirroring NVIDIA's own Donut framework (DeviceManager_VK.cpp).

#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring> // std::strcmp — device-extension and validation-layer name comparisons
#include <vector>

#include <Assisi/Chiara/Profile.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/Platform.hpp>
#include <Assisi/Render/Vulkan/VulkanContext.hpp>
#include <Assisi/Window/WindowContext.hpp>

#define VKD VULKAN_HPP_DEFAULT_DISPATCHER

namespace Assisi::Render::Vulkan
{
namespace
{

constexpr const char *kValidationLayer = "VK_LAYER_KHRONOS_validation";

#ifdef NDEBUG
constexpr bool kValidateByDefault = false;
#else
constexpr bool kValidateByDefault = true;
#endif

// GPU markers need VK_EXT_debug_utils too, whether or not anything validates.
#if !defined(NDEBUG) || defined(ASSISI_ENABLE_GPU_MARKERS)
constexpr bool kDebugUtilsByDefault = true;
#else
constexpr bool kDebugUtilsByDefault = false;
#endif

// Errors the validation layer and NVRHI have reported. Atomic: the layer
// reports from whichever thread made the offending call.
std::atomic<uint32_t> g_validationErrors{0u};

// Routes every validation message into Core::Log. Returns VK_FALSE so the
// offending Vulkan call is NOT aborted — we want to observe, not intercept.
VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                                             const VkDebugUtilsMessengerCallbackDataEXT *data, void * /*userData*/)
{
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        g_validationErrors.fetch_add(1u, std::memory_order_relaxed);
        Core::Log::Error("[Vulkan] {}", data->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        Core::Log::Warn("[Vulkan] {}", data->pMessage);
    }
    else
    {
        Core::Log::Info("[Vulkan] {}", data->pMessage);
    }
    return VK_FALSE;
}

VkDebugUtilsMessengerCreateInfoEXT MakeDebugMessengerCreateInfo()
{
    VkDebugUtilsMessengerCreateInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    // Warnings + errors only; the info/verbose streams are noise at this stage.
    info.messageSeverity =
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    info.pfnUserCallback = DebugCallback;
    return info;
}

bool IsValidationLayerAvailable()
{
    uint32_t count = 0;
    VKD.vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    VKD.vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const VkLayerProperties &layer : layers)
        if (std::strcmp(layer.layerName, kValidationLayer) == 0)
            return true;
    return false;
}

// What the instance is created with.
struct InstanceFeatures
{
    // The Khronos validation layer.
    bool validation = false;
    // Hazards between commands on top of the layer's usual checks. Slow, so only
    // where a check was asked for.
    bool synchronizationValidation = false;
    // VK_EXT_debug_utils, which the layer reports through and GPU markers need.
    bool debugUtils = false;
};

// The features @p validation asks for, or nullopt when it requires the layer
// and the layer is not installed.
std::optional<InstanceFeatures> ChooseInstanceFeatures(Validation validation)
{
    const bool required = validation == Validation::Required;
    const bool wanted = required || kValidateByDefault;
    const bool available = wanted && IsValidationLayerAvailable();
    if (wanted && !available)
    {
        if (required)
        {
            Core::Log::Error("VulkanContext: validation is required, but the validation layer '{}' is not "
                             "installed; install the Vulkan SDK or your distribution's Vulkan validation layers.",
                             kValidationLayer);
            return std::nullopt;
        }
        Core::Log::Warn("VulkanContext: validation layer '{}' not available; "
                        "install the Vulkan SDK to enable GPU debug output.",
                        kValidationLayer);
    }
    return InstanceFeatures{.validation = available,
                            .synchronizationValidation = available && required,
                            .debugUtils = available || kDebugUtilsByDefault};
}

VkInstance CreateInstance(const InstanceFeatures &features)
{
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Assisi";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "Assisi";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_3;

    uint32_t glfwExtensionCount = 0;
    const char **glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwExtensionCount);

    std::vector<const char *> extensions(glfwExtensions, glfwExtensions + glfwExtensionCount);
    std::vector<const char *> layers;

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;

    // VK_EXT_debug_utils carries two unrelated things: the validation messenger
    // (expensive) and command-buffer labels (free, and what RenderDoc/Nsight
    // read to show engine pass names instead of anonymous draws). Hence the two
    // independent conditions — nvrhi's beginMarker() is a silent no-op without
    // the extension, so an optimized marker build needs it too.
    if (features.debugUtils)
    {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    // The layer turns spec violations into log messages instead of silent UB.
    // Chaining the messenger create-info onto pNext also captures issues raised
    // during vkCreateInstance / vkDestroyInstance themselves.
    VkDebugUtilsMessengerCreateInfoEXT debugInfo = MakeDebugMessengerCreateInfo();
    const VkValidationFeatureEnableEXT synchronization = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT validationFeatures{};
    if (features.validation)
    {
        layers.push_back(kValidationLayer);
        createInfo.pNext = &debugInfo;
    }
    if (features.synchronizationValidation)
    {
        extensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
        validationFeatures.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
        validationFeatures.enabledValidationFeatureCount = 1u;
        validationFeatures.pEnabledValidationFeatures = &synchronization;
        debugInfo.pNext = &validationFeatures;
    }

    createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    createInfo.ppEnabledExtensionNames = extensions.data();
    createInfo.enabledLayerCount = static_cast<uint32_t>(layers.size());
    createInfo.ppEnabledLayerNames = layers.data();

    VkInstance instance = VK_NULL_HANDLE;
    if (VKD.vkCreateInstance(&createInfo, nullptr, &instance) != VK_SUCCESS)
    {
        return VK_NULL_HANDLE;
    }
    return instance;
}

struct PhysicalDeviceChoice
{
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    uint32_t graphicsQueueFamily = 0;
};

// The requirements CreateLogicalDevice enables unconditionally: a Vulkan 1.3
// device (the feature structs it chains are 1.3-promoted), the swapchain
// extension, and the timeline-semaphore / synchronization2 / dynamic-rendering
// features NVRHI assumes. Verified here so selection and creation agree on
// requirements — a device that can't satisfy them is skipped in favour of one
// that can, instead of being chosen and then failing vkCreateDevice with a
// generic error (e.g. a compute-only or pre-1.3 adapter enumerated first).
bool DeviceMeetsRequirements(VkPhysicalDevice device, const VkPhysicalDeviceProperties &props)
{
    if (props.apiVersion < VK_API_VERSION_1_3)
    {
        Core::Log::Info("  rejected: reports Vulkan {}.{}, need 1.3", VK_API_VERSION_MAJOR(props.apiVersion),
                        VK_API_VERSION_MINOR(props.apiVersion));
        return false;
    }

    uint32_t extensionCount = 0;
    VKD.vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, nullptr);
    std::vector<VkExtensionProperties> extensions(extensionCount);
    VKD.vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, extensions.data());

    const bool hasSwapchain =
        std::any_of(extensions.begin(), extensions.end(), [](const VkExtensionProperties &ext)
                    { return std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0; });
    if (!hasSwapchain)
    {
        Core::Log::Info("  rejected: missing {}", VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        return false;
    }

    // Query the promoted feature structs (core since Vulkan 1.1, and the instance
    // requests 1.3) to confirm the three NVRHI relies on are actually supported.
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.pNext = &features13;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &features12;

    VKD.vkGetPhysicalDeviceFeatures2(device, &features2);

    if (features12.timelineSemaphore != VK_TRUE || features13.synchronization2 != VK_TRUE ||
        features13.dynamicRendering != VK_TRUE || features13.shaderDemoteToHelperInvocation != VK_TRUE)
    {
        Core::Log::Info("  rejected: missing a required feature (timelineSemaphore={}, "
                        "synchronization2={}, dynamicRendering={}, shaderDemoteToHelperInvocation={})",
                        features12.timelineSemaphore == VK_TRUE, features13.synchronization2 == VK_TRUE,
                        features13.dynamicRendering == VK_TRUE, features13.shaderDemoteToHelperInvocation == VK_TRUE);
        return false;
    }

    // Descriptor indexing / bindless (GPU-driven stage D). These are Vulkan 1.2
    // *core* but *optional* feature bits, so a 1.3 device can still lack them.
    // The bindless material table needs an unbounded, partially-bound,
    // non-uniformly-indexed sampled-image array, and the indirect-draw stages
    // need drawIndirectCount. The table is also update-after-bind
    // (nvrhi-bindless-update-after-bind.patch): without it its capacity counts
    // against the ordinary per-stage sampled-image limit, 200 on Intel, and the
    // mesh pipelines fail to build. Required here (well before D) so unsupported
    // hardware fails loudly at selection instead of mid-migration. Must stay in
    // lock-step with the enables in CreateLogicalDevice.
    if (features12.descriptorIndexing != VK_TRUE || features12.runtimeDescriptorArray != VK_TRUE ||
        features12.shaderSampledImageArrayNonUniformIndexing != VK_TRUE ||
        features12.descriptorBindingPartiallyBound != VK_TRUE ||
        features12.descriptorBindingVariableDescriptorCount != VK_TRUE ||
        features12.descriptorBindingSampledImageUpdateAfterBind != VK_TRUE || features12.drawIndirectCount != VK_TRUE)
    {
        Core::Log::Info("  rejected: missing bindless/descriptor-indexing support "
                        "(descriptorIndexing={}, runtimeDescriptorArray={}, "
                        "shaderSampledImageArrayNonUniformIndexing={}, descriptorBindingPartiallyBound={}, "
                        "descriptorBindingVariableDescriptorCount={}, "
                        "descriptorBindingSampledImageUpdateAfterBind={}, drawIndirectCount={})",
                        features12.descriptorIndexing == VK_TRUE, features12.runtimeDescriptorArray == VK_TRUE,
                        features12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE,
                        features12.descriptorBindingPartiallyBound == VK_TRUE,
                        features12.descriptorBindingVariableDescriptorCount == VK_TRUE,
                        features12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE,
                        features12.drawIndirectCount == VK_TRUE);
        return false;
    }

    // Multi-draw indirect (GPU-driven stage E). The mesh pass issues the whole
    // frame as one vkCmdDrawIndexedIndirect over a CPU-built command buffer whose
    // batches carry a non-zero firstInstance (each instanced draw starts partway
    // into the shared instance buffer) — so both the multi-draw feature and the
    // firstInstance-in-indirect feature are required. Both are Vulkan 1.0 *core*
    // but optional bits (VkPhysicalDeviceFeatures), near-universal on desktop.
    // Checked here so unsupported hardware fails at selection, not mid-frame; must
    // stay in lock-step with the enables in CreateLogicalDevice.
    if (features2.features.multiDrawIndirect != VK_TRUE || features2.features.drawIndirectFirstInstance != VK_TRUE)
    {
        Core::Log::Info("  rejected: missing indirect-draw support (multiDrawIndirect={}, "
                        "drawIndirectFirstInstance={})",
                        features2.features.multiDrawIndirect == VK_TRUE,
                        features2.features.drawIndirectFirstInstance == VK_TRUE);
        return false;
    }

    // Shadow depth passes cap their slope-scaled bias with depthBiasClamp (see
    // ShadowDepthRenderer's ApplyDepthBias). Without the feature Vulkan requires
    // the clamp to be zero, and a zero clamp lets a caster seen edge-on push its
    // own depth past every receiver behind it. Core 1.0 but optional; every
    // desktop driver has it. Lock-step with the enable in CreateLogicalDevice.
    if (features2.features.depthBiasClamp != VK_TRUE)
    {
        Core::Log::Info("  rejected: missing depthBiasClamp");
        return false;
    }

    // The sun's cascades flatten casters above their near plane onto it by
    // clamping each fragment's depth (ShadowDepthRenderer). Clamping vertices
    // instead bends every triangle that crosses the plane, and the far plane
    // then cuts tall casters short. Core 1.0 but optional; every desktop driver
    // has it. Lock-step with the enable in CreateLogicalDevice.
    if (features2.features.depthClamp != VK_TRUE)
    {
        Core::Log::Info("  rejected: missing depthClamp");
        return false;
    }

    // Water dims what is behind it by a colour, not one number, so shallows
    // turn the hue of the water: a second output from its fragment shader is
    // the blend's factor. Core 1.0 but optional; every desktop driver has it.
    // Lock-step with the enable in CreateLogicalDevice.
    if (features2.features.dualSrcBlend != VK_TRUE)
    {
        Core::Log::Info("  rejected: missing dualSrcBlend");
        return false;
    }

    return true;
}

std::optional<PhysicalDeviceChoice> ChoosePhysicalDevice(VkInstance instance, VkSurfaceKHR surface)
{
    uint32_t deviceCount = 0;
    VKD.vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
    if (deviceCount == 0)
    {
        return std::nullopt;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    VKD.vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());

    std::optional<PhysicalDeviceChoice> best;

    for (VkPhysicalDevice device : devices)
    {
        uint32_t queueFamilyCount = 0;
        VKD.vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        VKD.vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

        std::optional<uint32_t> graphicsFamily;
        for (uint32_t i = 0; i < queueFamilyCount; ++i)
        {
            const bool hasGraphics = (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;

            VkBool32 presentSupport = VK_FALSE;
            VKD.vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);

            if (hasGraphics && presentSupport == VK_TRUE)
            {
                graphicsFamily = i;
                break;
            }
        }

        if (!graphicsFamily.has_value())
        {
            continue;
        }

        VkPhysicalDeviceProperties props{};
        VKD.vkGetPhysicalDeviceProperties(device, &props);

        const bool isDiscrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;

        Core::Log::Info("Vulkan candidate: {} ({})", props.deviceName, isDiscrete ? "discrete" : "integrated/other");

        // Selection must agree with CreateLogicalDevice's hard requirements, or a
        // capable-looking-but-unsupported device gets chosen and then fails at
        // vkCreateDevice. Skip any that can't satisfy them and keep looking.
        if (!DeviceMeetsRequirements(device, props))
        {
            continue;
        }

        if (!best.has_value() || isDiscrete)
        {
            best = PhysicalDeviceChoice{device, *graphicsFamily};
            if (isDiscrete)
            {
                break;
            }
        }
    }

    return best;
}

VkDevice CreateLogicalDevice(VkPhysicalDevice physicalDevice, uint32_t graphicsQueueFamily, bool enableAnisotropy,
                             bool enableTextureCompressionBc)
{
    const float queuePriority = 1.0f;

    VkDeviceQueueCreateInfo queueCreateInfo{};
    queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueCreateInfo.queueFamilyIndex = graphicsQueueFamily;
    queueCreateInfo.queueCount = 1;
    queueCreateInfo.pQueuePriorities = &queuePriority;

    const char *deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

    // NVRHI's Vulkan backend uses these features unconditionally and assumes the
    // caller enabled them at device creation: timeline semaphores (queue
    // tracking), synchronization2 (vkCmdPipelineBarrier2), and dynamic rendering
    // (it emits no render-pass objects). All are Vulkan 1.3 core — enable them
    // through the promoted feature structs chained onto pNext. Without this the
    // driver silently tolerates the violations on some vendors (NVIDIA) while
    // the barrier2 entry point isn't even loaded, which asserts in debug.
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.synchronization2 = VK_TRUE;
    features13.dynamicRendering = VK_TRUE;
    // The scene fragment shaders compile `discard` to SPIR-V DemoteToHelperInvocation
    // (DXC's default), whose capability requires this bit — without it the shader
    // modules trip a validation error. Vulkan 1.3 core; the device already requires 1.3.
    features13.shaderDemoteToHelperInvocation = VK_TRUE;

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.timelineSemaphore = VK_TRUE;
    // Descriptor indexing / bindless (GPU-driven stage D). Enabled so the device
    // is created bindless-ready: an unbounded, partially-bound, non-uniformly-
    // indexed, update-after-bind sampled-image array for the material table, plus
    // drawIndirectCount for the indirect-draw stages. DeviceMeetsRequirements
    // already verified the chosen device supports all of these, so requesting
    // them here can't fail.
    features12.descriptorIndexing = VK_TRUE;
    features12.runtimeDescriptorArray = VK_TRUE;
    features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    features12.descriptorBindingPartiallyBound = VK_TRUE;
    features12.descriptorBindingVariableDescriptorCount = VK_TRUE;
    features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    features12.drawIndirectCount = VK_TRUE;
    features12.pNext = &features13;

    // Core 1.0 features. Anisotropic filtering is optional in the spec, so it is
    // only requested when the caller confirmed the device advertises it (see
    // Create()); requesting an unsupported feature fails vkCreateDevice outright.
    VkPhysicalDeviceFeatures coreFeatures{};
    coreFeatures.samplerAnisotropy = enableAnisotropy ? VK_TRUE : VK_FALSE;
    // Indirect draws (GPU-driven stage E): the mesh pass submits the frame as a
    // single multi-draw over a CPU-built command buffer whose batches use a
    // non-zero firstInstance. DeviceMeetsRequirements already verified both bits.
    coreFeatures.multiDrawIndirect = VK_TRUE;
    coreFeatures.drawIndirectFirstInstance = VK_TRUE;
    // The shadow passes' slope-bias cap. DeviceMeetsRequirements verified it.
    coreFeatures.depthBiasClamp = VK_TRUE;
    // The cascades' per-fragment pancaking. DeviceMeetsRequirements verified it.
    coreFeatures.depthClamp = VK_TRUE;
    // Water's coloured see-through blend. DeviceMeetsRequirements verified it.
    coreFeatures.dualSrcBlend = VK_TRUE;
    // Block-compressed textures. Requested only when the device advertises it, for
    // the same reason anisotropy is: asking for a feature the device lacks fails
    // vkCreateDevice outright. Unlike the features above it is not a requirement —
    // a device without it renders from uncompressed textures instead, so this is a
    // capability the asset path reads back rather than a reason to reject hardware.
    coreFeatures.textureCompressionBC = enableTextureCompressionBc ? VK_TRUE : VK_FALSE;

    VkDeviceCreateInfo deviceCreateInfo{};
    deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceCreateInfo.pNext = &features12;
    deviceCreateInfo.queueCreateInfoCount = 1;
    deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;
    deviceCreateInfo.enabledExtensionCount = 1;
    deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions;
    deviceCreateInfo.pEnabledFeatures = &coreFeatures;

    VkDevice device = VK_NULL_HANDLE;
    if (VKD.vkCreateDevice(physicalDevice, &deviceCreateInfo, nullptr, &device) != VK_SUCCESS)
    {
        return VK_NULL_HANDLE;
    }
    return device;
}

nvrhi::Format ToNvrhiFormat(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_B8G8R8A8_UNORM:
        return nvrhi::Format::BGRA8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB:
        return nvrhi::Format::SBGRA8_UNORM;
    default:
        return nvrhi::Format::UNKNOWN;
    }
}

struct DepthFormatChoice
{
    VkFormat vk = VK_FORMAT_UNDEFINED;
    nvrhi::Format nvrhiFmt = nvrhi::Format::UNKNOWN;
};

// Float depth first: the scene's reversed Z (Render/SceneDepth.hpp) keeps
// distant surfaces apart only in a float format, and nothing uses stencil, so
// plain D32 is the whole want. The integer format stays as a last resort, which
// still draws correctly but fights at a distance. Returns {UNDEFINED, UNKNOWN}
// if the device supports none, which the caller treats as a hard failure.
DepthFormatChoice ChooseDepthFormat(VkPhysicalDevice physicalDevice)
{
    const std::array<DepthFormatChoice, 3> candidates{{
        {VK_FORMAT_D32_SFLOAT, nvrhi::Format::D32},
        {VK_FORMAT_D32_SFLOAT_S8_UINT, nvrhi::Format::D32S8},
        {VK_FORMAT_D24_UNORM_S8_UINT, nvrhi::Format::D24S8},
    }};

    for (const DepthFormatChoice &candidate : candidates)
    {
        VkFormatProperties props{};
        VKD.vkGetPhysicalDeviceFormatProperties(physicalDevice, candidate.vk, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
            return candidate;
    }

    return {};
}

// Logs the driver and the descriptor limits a pipeline layout is checked against.
// A pipeline that builds on one GPU and not another usually comes down to one of
// these, and a player's log is the only place the other GPU's values are seen.
void LogDeviceDetails(VkPhysicalDevice device, const VkPhysicalDeviceProperties &props)
{
    VkPhysicalDeviceVulkan12Properties props12{};
    props12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &props12;
    VKD.vkGetPhysicalDeviceProperties2(device, &props2);

    const VkPhysicalDeviceLimits &limits = props.limits;
    Core::Log::Info("VulkanContext: driver {} ({}), driver version 0x{:08x}, Vulkan {}.{}.{}, "
                    "vendor 0x{:04x}, device 0x{:04x}",
                    props12.driverName, props12.driverInfo, props.driverVersion,
                    VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
                    VK_API_VERSION_PATCH(props.apiVersion), props.vendorID, props.deviceID);
    Core::Log::Info("VulkanContext: per-stage descriptor limits: sampled images {}, samplers {}, "
                    "storage buffers {}, uniform buffers {}, resources {}; bound sets {}",
                    limits.maxPerStageDescriptorSampledImages, limits.maxPerStageDescriptorSamplers,
                    limits.maxPerStageDescriptorStorageBuffers, limits.maxPerStageDescriptorUniformBuffers,
                    limits.maxPerStageResources, limits.maxBoundDescriptorSets);
    Core::Log::Info("VulkanContext: per-set descriptor limits: sampled images {}, storage buffers {}; "
                    "update-after-bind per-stage sampled images {}, resources {}, per-set sampled images {}",
                    limits.maxDescriptorSetSampledImages, limits.maxDescriptorSetStorageBuffers,
                    props12.maxPerStageDescriptorUpdateAfterBindSampledImages,
                    props12.maxPerStageUpdateAfterBindResources,
                    props12.maxDescriptorSetUpdateAfterBindSampledImages);
}

// NVRHI reports what it detects (and, patched, what the driver answered when a
// pipeline would not build) through this. Without one it has nowhere to say it,
// and its Vulkan backend calls the callback without checking for null. Static
// because the device holds the pointer for its whole life.
class NvrhiMessageLog final : public nvrhi::IMessageCallback
{
public:
    void message(nvrhi::MessageSeverity severity, const char *messageText) override
    {
        switch (severity)
        {
        case nvrhi::MessageSeverity::Info:
            Core::Log::Info("[NVRHI] {}", messageText);
            break;
        case nvrhi::MessageSeverity::Warning:
            Core::Log::Warn("[NVRHI] {}", messageText);
            break;
        case nvrhi::MessageSeverity::Error:
        case nvrhi::MessageSeverity::Fatal:
            // NVRHI's own checks, counted with the layer's: a binding set that
            // does not match its layout is as wrong as a missing barrier.
            g_validationErrors.fetch_add(1u, std::memory_order_relaxed);
            Core::Log::Error("[NVRHI] {}", messageText);
            break;
        }
    }
};

NvrhiMessageLog g_nvrhiMessageLog;

} // namespace

uint32_t VulkanContext::ValidationErrorCount()
{
    return g_validationErrors.load(std::memory_order_relaxed);
}

std::unique_ptr<VulkanContext> VulkanContext::Create(const Assisi::Window::WindowContext &window,
                                                     Window::WindowSize size, Validation validation)
{
    // Bootstrap the dynamic dispatcher: load vulkan-1.dll ourselves and resolve
    // vkGetInstanceProcAddr from it, since there's no SDK import lib to link.
    static vk::detail::DynamicLoader s_dynamicLoader;
    static bool s_dispatcherBootstrapped = false;
    if (!s_dispatcherBootstrapped)
    {
        auto getInstanceProcAddr = s_dynamicLoader.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
        VKD.init(getInstanceProcAddr);
        s_dispatcherBootstrapped = true;
    }

    auto context = std::unique_ptr<VulkanContext>(new VulkanContext());

    const std::optional<InstanceFeatures> features = ChooseInstanceFeatures(validation);
    if (!features)
    {
        return nullptr;
    }
    context->_validating = features->validation;
    context->_debugUtils = features->debugUtils;
    if (features->validation)
    {
        Core::Log::Info("VulkanContext: the validation layer checks this device{}.",
                        features->synchronizationValidation ? ", synchronisation included" : "");
    }
    context->_instance = CreateInstance(*features);
    if (context->_instance == VK_NULL_HANDLE)
    {
        Core::Log::Error("VulkanContext: vkCreateInstance failed.");
        Core::ShowErrorDialog("Assisi - Vulkan unavailable",
                              "Could not initialize Vulkan.\n\n"
                              "Assisi renders with Vulkan 1.3 and could not create a Vulkan instance. "
                              "This usually means the graphics drivers are missing or out of date.\n\n"
                              "Please install or update your graphics drivers. For details, see the newest "
                              "assisi-*.log file next to the game.");
        return nullptr;
    }
    VKD.init(vk::Instance(context->_instance));
    context->CreateDebugMessenger();

    if (glfwCreateWindowSurface(context->_instance, window.NativeHandle(), nullptr, &context->_surface) != VK_SUCCESS)
    {
        Core::Log::Error("VulkanContext: glfwCreateWindowSurface failed.");
        return nullptr;
    }

    auto physicalDeviceChoice = ChoosePhysicalDevice(context->_instance, context->_surface);
    if (!physicalDeviceChoice.has_value())
    {
        Core::Log::Error("VulkanContext: no suitable Vulkan physical device found.");
        Core::ShowErrorDialog("Assisi - Unsupported graphics device",
                              "No compatible GPU was found.\n\n"
                              "Assisi requires a graphics device with Vulkan 1.3 support "
                              "(dynamic rendering, synchronization2, and timeline semaphores).\n\n"
                              "Please update your graphics drivers. If they are already up to date, "
                              "your GPU is likely too old to run Assisi. For details, see the newest "
                              "assisi-*.log file next to the game.");
        return nullptr;
    }
    context->_physicalDevice = physicalDeviceChoice->physicalDevice;
    context->_graphicsQueueFamily = physicalDeviceChoice->graphicsQueueFamily;

    VkPhysicalDeviceProperties chosenProps{};
    VKD.vkGetPhysicalDeviceProperties(context->_physicalDevice, &chosenProps);
    Core::Log::Info("VulkanContext: selected device {}", chosenProps.deviceName);
    context->_deviceName = chosenProps.deviceName;
    LogDeviceDetails(context->_physicalDevice, chosenProps);

    // Anisotropic filtering: enable it only if the device supports it, and clamp
    // the sampler request to the device's limit. 8x is a good quality/cost
    // default for texture minification at grazing angles (plain trilinear
    // over-blurs there); samplers read this back via GetMaxAnisotropy().
    constexpr float kDesiredMaxAnisotropy = 8.0f;
    VkPhysicalDeviceFeatures supportedFeatures{};
    VKD.vkGetPhysicalDeviceFeatures(context->_physicalDevice, &supportedFeatures);
    const bool anisotropySupported = supportedFeatures.samplerAnisotropy == VK_TRUE;
    context->_maxAnisotropy =
        anisotropySupported ? std::min(kDesiredMaxAnisotropy, chosenProps.limits.maxSamplerAnisotropy) : 1.0f;

    // Block-compressed textures. Optional rather than required: a device without
    // it still renders, from uncompressed textures at four times the memory. It is
    // reported because that difference is otherwise invisible until something runs
    // out of video memory on hardware nobody tested.
    context->_textureCompressionBc = supportedFeatures.textureCompressionBC == VK_TRUE;
    if (!context->_textureCompressionBc)
    {
        Core::Log::Warn("VulkanContext: device does not support BC texture compression; "
                        "textures stay uncompressed and cost four times the memory.");
    }

    context->_device = CreateLogicalDevice(context->_physicalDevice, context->_graphicsQueueFamily,
                                           anisotropySupported, context->_textureCompressionBc);
    if (context->_device == VK_NULL_HANDLE)
    {
        Core::Log::Error("VulkanContext: vkCreateDevice failed.");
        return nullptr;
    }
    VKD.init(vk::Device(context->_device));

    VKD.vkGetDeviceQueue(context->_device, context->_graphicsQueueFamily, 0, &context->_graphicsQueue);

    const char *deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

    // nvrhi does not query the instance for what we enabled — it believes this
    // list, and gates features on it. beginMarker()/endMarker() check
    // `extensions.EXT_debug_utils` and silently do nothing when it is unset, so
    // omitting this makes every GPU marker a no-op with no diagnostic anywhere.
    // Must stay in step with the extensions CreateInstance() actually enables.
    std::vector<const char *> instanceExtensions;
    if (context->_debugUtils)
    {
        instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    nvrhi::vulkan::DeviceDesc nvrhiDeviceDesc;
    nvrhiDeviceDesc.instance = context->_instance;
    nvrhiDeviceDesc.physicalDevice = context->_physicalDevice;
    nvrhiDeviceDesc.device = context->_device;
    nvrhiDeviceDesc.graphicsQueue = context->_graphicsQueue;
    nvrhiDeviceDesc.graphicsQueueIndex = static_cast<int>(context->_graphicsQueueFamily);
    nvrhiDeviceDesc.deviceExtensions = deviceExtensions;
    nvrhiDeviceDesc.numDeviceExtensions = 1;
    nvrhiDeviceDesc.instanceExtensions = instanceExtensions.data();
    nvrhiDeviceDesc.numInstanceExtensions = instanceExtensions.size();
    nvrhiDeviceDesc.errorCB = &g_nvrhiMessageLog;

    context->_nvrhiDeviceHandle = nvrhi::vulkan::createDevice(nvrhiDeviceDesc);
    if (!context->_nvrhiDeviceHandle)
    {
        Core::Log::Error("VulkanContext: nvrhi::vulkan::createDevice failed.");
        return nullptr;
    }
    context->_nvrhiDevice = context->_nvrhiDeviceHandle;

    if (!context->CreateSwapchainResources(static_cast<uint32_t>(size.Width), static_cast<uint32_t>(size.Height)))
    {
        Core::Log::Error("VulkanContext: initial swapchain creation failed.");
        return nullptr;
    }

    // One image-available semaphore and one event query per in-flight slot. The
    // render-finished semaphores are per swapchain image and were created inside
    // CreateSwapchainResources() above.
    {
        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        for (uint32_t i = 0; i < kFramesInFlight; ++i)
        {
            if (VKD.vkCreateSemaphore(context->_device, &semInfo, nullptr, &context->_imageAvailableSemaphores[i]) !=
                VK_SUCCESS)
            {
                Core::Log::Error("VulkanContext: vkCreateSemaphore failed.");
                return nullptr;
            }
            context->_frameQueries[i] = context->_nvrhiDevice->createEventQuery();
            context->_timerQueries[i] = context->_nvrhiDevice->createTimerQuery();

            // The per-pass pool is created up front even though pass timing
            // starts off: creating queries on the first frame someone ticks the
            // profiling box would put the allocation inside the frame they are
            // about to measure. Idle queries cost a handle each.
            for (nvrhi::TimerQueryHandle &query : context->_passTimers[i].queries)
            {
                query = context->_nvrhiDevice->createTimerQuery();
            }
        }
    }

    context->_commandList = context->_nvrhiDevice->createCommandList();

    return context;
}

uint32_t VulkanContext::GetMaxUsableSampleCount() const
{
    if (_physicalDevice == VK_NULL_HANDLE)
    {
        return 1u;
    }

    VkPhysicalDeviceProperties props{};
    VKD.vkGetPhysicalDeviceProperties(_physicalDevice, &props);

    // A render target needs BOTH its colour and depth attachments at the sample
    // count, so intersect the two masks — a device can advertise more colour
    // sample counts than depth ones.
    const VkSampleCountFlags counts =
        props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;

    if (counts & VK_SAMPLE_COUNT_64_BIT)
        return 64u;
    if (counts & VK_SAMPLE_COUNT_32_BIT)
        return 32u;
    if (counts & VK_SAMPLE_COUNT_16_BIT)
        return 16u;
    if (counts & VK_SAMPLE_COUNT_8_BIT)
        return 8u;
    if (counts & VK_SAMPLE_COUNT_4_BIT)
        return 4u;
    if (counts & VK_SAMPLE_COUNT_2_BIT)
        return 2u;
    return 1u;
}

bool VulkanContext::CreateSwapchainResources(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
    {
        return false; // minimized — nothing to create yet
    }

    VkSurfaceCapabilitiesKHR capabilities{};
    if (VKD.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physicalDevice, _surface, &capabilities) != VK_SUCCESS)
    {
        Core::Log::Error("VulkanContext: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed.");
        return false;
    }

    uint32_t formatCount = 0;
    VKD.vkGetPhysicalDeviceSurfaceFormatsKHR(_physicalDevice, _surface, &formatCount, nullptr);
    if (formatCount == 0)
    {
        Core::Log::Error("VulkanContext: surface reports no available formats.");
        return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    VKD.vkGetPhysicalDeviceSurfaceFormatsKHR(_physicalDevice, _surface, &formatCount, formats.data());

    // Take the ideal pair, else any mappable non-sRGB format, else a mappable sRGB
    // one with a warning that names the symptom, else fail while saying why. Never
    // just formats[0]: an unmappable format (ToNvrhiFormat -> UNKNOWN) fails
    // swapchain creation far below with a message about NVRHI rather than about the
    // surface, and an _SRGB format maps fine but makes the hardware apply the sRGB
    // transfer function to values the tone map has *already* encoded (tonemap.frag
    // owns the encode, whichever operator is selected) — a washed-out image with
    // no error anywhere.
    // The last stage of the post chain writes display values, so the surface must
    // be the one that passes them through: linear (UNORM).
    const auto isSrgb = [](VkFormat f) { return f == VK_FORMAT_B8G8R8A8_SRGB; };

    const VkSurfaceFormatKHR *ideal = nullptr;
    const VkSurfaceFormatKHR *linearFallback = nullptr;
    const VkSurfaceFormatKHR *srgbFallback = nullptr;
    for (const auto &f : formats)
    {
        if (ToNvrhiFormat(f.format) == nvrhi::Format::UNKNOWN)
        {
            continue; // nothing downstream can bind it
        }
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            ideal = &f;
            break;
        }
        if (!isSrgb(f.format))
        {
            if (linearFallback == nullptr)
                linearFallback = &f;
        }
        else if (srgbFallback == nullptr)
        {
            srgbFallback = &f;
        }
    }

    const VkSurfaceFormatKHR *pick = ideal != nullptr            ? ideal
                                     : linearFallback != nullptr ? linearFallback
                                                                 : srgbFallback;
    if (pick == nullptr)
    {
        Core::Log::Error("VulkanContext: the surface advertises {} format(s), none of which NVRHI can map "
                         "(only B8G8R8A8 UNORM/SRGB are supported). Cannot create a swapchain.",
                         formats.size());
        return false;
    }
    if (pick == srgbFallback)
    {
        Core::Log::Warn("VulkanContext: no linear (UNORM) surface format available; falling back to an sRGB "
                        "one. The tone map pass already encodes, so the hardware will encode a second time "
                        "and the image will look washed out.");
    }
    const VkSurfaceFormatKHR chosenFormat = *pick;

    VkExtent2D extent = capabilities.currentExtent;
    if (extent.width == 0xFFFFFFFF)
    {
        extent.width = width;
        extent.height = height;
    }

    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount)
    {
        imageCount = capabilities.maxImageCount;
    }

    VkSwapchainKHR oldSwapchain = _swapchain;

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = _surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = chosenFormat.format;
    createInfo.imageColorSpace = chosenFormat.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    // The scene renders into the swapchain image as a colour attachment; when no
    // AA mode is active the frame also *clears* it directly (Application::OnRender
    // → clearTextureFloat), which is a transfer, so the image must additionally
    // declare TRANSFER_DST — without it that clear is a spec violation (validation
    // fires; the driver merely tolerates it). Guarded by the surface's advertised
    // usage, though every real presentation engine supports TRANSFER_DST.
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
    {
        createInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    // A frame capture copies the finished image out of the swapchain.
    if (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
    {
        createInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha =
        _seeThrough ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR : VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = ChoosePresentMode();
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = oldSwapchain;

    VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
    if (VKD.vkCreateSwapchainKHR(_device, &createInfo, nullptr, &newSwapchain) != VK_SUCCESS)
    {
        Core::Log::Error("VulkanContext: vkCreateSwapchainKHR failed.");
        return false;
    }

    // Tear down the resources tied to the old swapchain now that the new one exists.
    DestroySwapchainResources();
    if (oldSwapchain != VK_NULL_HANDLE)
    {
        VKD.vkDestroySwapchainKHR(_device, oldSwapchain, nullptr);
    }

    _swapchain = newSwapchain;
    _presentMode = createInfo.presentMode;
    _swapchainFormat = chosenFormat.format;
    _swapchainExtent = extent;

    // Past this point the old swapchain and its resources are gone, so we can no
    // longer "leave the previous swapchain intact" on failure. Any late step that
    // fails calls ResetToNoSwapchain() before returning, so BeginFrame's
    // `_swapchain == VK_NULL_HANDLE` guard short-circuits and a later Resize() can
    // retry cleanly, rather than BeginFrame indexing into empty vectors.
    uint32_t actualImageCount = 0;
    VKD.vkGetSwapchainImagesKHR(_device, _swapchain, &actualImageCount, nullptr);
    _swapchainImages.resize(actualImageCount);
    VKD.vkGetSwapchainImagesKHR(_device, _swapchain, &actualImageCount, _swapchainImages.data());

    // One render-finished semaphore per swapchain image (see the header note on
    // why these are per-image rather than per in-flight slot). Tied to the
    // swapchain's lifetime — DestroySwapchainResources() frees them.
    _renderFinishedSemaphores.resize(_swapchainImages.size());
    {
        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        for (VkSemaphore &semaphore : _renderFinishedSemaphores)
        {
            if (VKD.vkCreateSemaphore(_device, &semInfo, nullptr, &semaphore) != VK_SUCCESS)
            {
                Core::Log::Error("VulkanContext: vkCreateSemaphore (render-finished) failed.");
                ResetToNoSwapchain();
                return false;
            }
        }
    }

    const nvrhi::Format colorFormat = ToNvrhiFormat(_swapchainFormat);
    if (colorFormat == nvrhi::Format::UNKNOWN)
    {
        Core::Log::Error("VulkanContext: swapchain format {} has no NVRHI mapping.",
                         static_cast<int32_t>(_swapchainFormat));
        ResetToNoSwapchain();
        return false;
    }

    for (VkImage image : _swapchainImages)
    {
        nvrhi::TextureDesc textureDesc;
        textureDesc.width = _swapchainExtent.width;
        textureDesc.height = _swapchainExtent.height;
        textureDesc.format = colorFormat;
        textureDesc.isRenderTarget = true;
        textureDesc.debugName = "SwapchainImage";
        textureDesc.enableAutomaticStateTracking(nvrhi::ResourceStates::Present);

        nvrhi::TextureHandle texture =
            _nvrhiDevice->createHandleForNativeTexture(nvrhi::ObjectTypes::VK_Image, nvrhi::Object(image), textureDesc);
        _swapchainTextures.push_back(texture);
    }

    const DepthFormatChoice depthFormat = ChooseDepthFormat(_physicalDevice);
    if (depthFormat.nvrhiFmt == nvrhi::Format::UNKNOWN)
    {
        Core::Log::Error("VulkanContext: no supported depth-stencil format found.");
        ResetToNoSwapchain();
        return false;
    }
    _depthFormat = depthFormat.vk;

    nvrhi::TextureDesc depthDesc;
    depthDesc.width = _swapchainExtent.width;
    depthDesc.height = _swapchainExtent.height;
    depthDesc.format = depthFormat.nvrhiFmt;
    depthDesc.isRenderTarget = true;
    depthDesc.debugName = "DepthBuffer";
    depthDesc.initialState = nvrhi::ResourceStates::DepthWrite;
    depthDesc.keepInitialState = true;
    _depthTexture = _nvrhiDevice->createTexture(depthDesc);

    for (const nvrhi::TextureHandle &colorTexture : _swapchainTextures)
    {
        nvrhi::FramebufferDesc fbDesc;
        fbDesc.addColorAttachment(colorTexture);
        fbDesc.setDepthAttachment(_depthTexture);
        _framebuffers.push_back(_nvrhiDevice->createFramebuffer(fbDesc));
    }

    return true;
}

void VulkanContext::DestroySwapchainResources()
{
    _framebuffers.clear();
    _depthTexture = nullptr;
    _swapchainTextures.clear();
    _swapchainImages.clear();

    // Callers wait for the device to go idle before recreating the swapchain, so
    // no present is still referencing these.
    for (VkSemaphore &semaphore : _renderFinishedSemaphores)
    {
        if (semaphore != VK_NULL_HANDLE)
            VKD.vkDestroySemaphore(_device, semaphore, nullptr);
    }
    _renderFinishedSemaphores.clear();
}

void VulkanContext::ResetToNoSwapchain()
{
    DestroySwapchainResources();
    if (_swapchain != VK_NULL_HANDLE)
    {
        VKD.vkDestroySwapchainKHR(_device, _swapchain, nullptr);
        _swapchain = VK_NULL_HANDLE;
    }
}

void VulkanContext::Resize(uint32_t width, uint32_t height)
{
    if (_device == VK_NULL_HANDLE)
    {
        return;
    }

    VKD.vkDeviceWaitIdle(_device);

    // A failure here is benign and intentionally not propagated. A zero-size
    // (minimized) window, or a failure before the old swapchain is torn down,
    // leaves the previous swapchain intact. A late failure (after teardown)
    // instead leaves us in a consistent no-swapchain state (_swapchain ==
    // VK_NULL_HANDLE). Either way BeginFrame() short-circuits and a later resize
    // recovers. Explicitly discarded to satisfy [[nodiscard]].
    (void)CreateSwapchainResources(width, height);
}

VkPresentModeKHR PresentModeFor(bool vsync, std::span<const VkPresentModeKHR> offered)
{
    if (!vsync)
    {
        for (const VkPresentModeKHR wanted : {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR})
        {
            if (std::ranges::contains(offered, wanted))
            {
                return wanted;
            }
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkPresentModeKHR VulkanContext::ChoosePresentMode() const
{
    uint32_t count = 0;
    VKD.vkGetPhysicalDeviceSurfacePresentModesKHR(_physicalDevice, _surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    VKD.vkGetPhysicalDeviceSurfacePresentModesKHR(_physicalDevice, _surface, &count, modes.data());
    return PresentModeFor(_vsyncRequested, modes);
}

void VulkanContext::SetVSync(bool enabled)
{
    if (_vsyncRequested == enabled || _device == VK_NULL_HANDLE)
    {
        return;
    }

    _vsyncRequested = enabled;
    VKD.vkDeviceWaitIdle(_device);

    // Recreate at the current extent with the new present mode. Benign on failure,
    // same as Resize(): either the old swapchain survives (early failure) or we end
    // up in a consistent no-swapchain state (late failure) that a resize recovers.
    (void)CreateSwapchainResources(_swapchainExtent.width, _swapchainExtent.height);
    if (!enabled && IsVSyncEnabled())
    {
        Core::Log::Warn("VulkanContext: this display cannot present without vsync, so vsync stays on.");
    }
}

bool VulkanContext::CanSeeThrough() const
{
    VkSurfaceCapabilitiesKHR capabilities{};
    return VKD.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_physicalDevice, _surface, &capabilities) == VK_SUCCESS &&
           (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0;
}

void VulkanContext::SetSeeThrough(bool seeThrough)
{
    if (_seeThrough == seeThrough || _device == VK_NULL_HANDLE || (seeThrough && !CanSeeThrough()))
    {
        return;
    }
    _seeThrough = seeThrough;
    VKD.vkDeviceWaitIdle(_device);
    // Benign on failure, as in SetVSync.
    (void)CreateSwapchainResources(_swapchainExtent.width, _swapchainExtent.height);
}

std::optional<RenderFrame> VulkanContext::BeginFrame()
{
    // A same-size OUT_OF_DATE (display-mode change, monitor hot-plug, compositor
    // restart) doesn't change the framebuffer dimensions, so the window resize
    // callback never fires and Resize() is never called — without this, rendering
    // would freeze forever. Rebuild here at the current surface extent
    // (CreateSwapchainResources re-queries capabilities.currentExtent, so the
    // passed extent is only the Wayland/no-currentExtent fallback). Keep the flag
    // set until a rebuild actually succeeds, so a transient failure (e.g. a frame
    // caught mid-minimize with a zero extent) simply retries next frame instead of
    // leaving us wedged with a stale swapchain.
    if (_swapchainStale && _device != VK_NULL_HANDLE)
    {
        VKD.vkDeviceWaitIdle(_device);
        (void)CreateSwapchainResources(_swapchainExtent.width, _swapchainExtent.height);
        if (_swapchain != VK_NULL_HANDLE)
        {
            _swapchainStale = false;
        }
    }

    if (_swapchain == VK_NULL_HANDLE)
    {
        return std::nullopt; // minimized; Resize() hasn't (re)created anything yet
    }

    const uint32_t slot = static_cast<uint32_t>(_frameCounter % kFramesInFlight);

    // Throttle to kFramesInFlight: block until the frame that last used THIS slot
    // has finished on the GPU — and only that frame, so the other in-flight frame
    // keeps executing rather than being drained with it. This gates reuse of the
    // slot's image-available semaphore and the ImGui buffers that frame
    // round-robined. Guarded by a per-slot flag so an early-out below
    // (stale swapchain) doesn't leave a query waited-but-never-reset.
    _lastGpuWaitMs = 0.0;
    if (_frameQueryPending[slot])
    {
        ASSISI_PROFILE_SCOPE("wait-frame-slot");
        const std::chrono::steady_clock::time_point waitStart = std::chrono::steady_clock::now();
        _nvrhiDevice->waitEventQuery(_frameQueries[slot]);
        _lastGpuWaitMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
        _nvrhiDevice->resetEventQuery(_frameQueries[slot]);

        // The event query just proved this slot's previous frame is done on the
        // GPU, so its timer query is already resolved — this read won't block.
        // getTimerQueryTime() clears the query's "started" flag, so the
        // beginTimerQuery() below can reuse it.
        _lastGpuFrameMs = _nvrhiDevice->getTimerQueryTime(_timerQueries[slot]) * 1000.0f;
        _frameQueryPending[slot] = false;

        // Same argument for the pass timers: the slot's frame is proven done, so
        // resolving them here cannot block either. They are published as a set
        // rather than incrementally, so a reader never sees half of one frame's
        // passes next to half of the previous one's.
        PassTimerSlot &timers = _passTimers[slot];
        if (timers.pending)
        {
            _resolvedPassTimings.clear();
            for (uint32_t i = 0; i < timers.used; ++i)
            {
                _resolvedPassTimings.push_back(
                    PassTiming{timers.names[i], _nvrhiDevice->getTimerQueryTime(timers.queries[i]) * 1000.0f});
            }
            timers.pending = false;
            EmitGpuTrackSlices(timers.frameBeginTicks);
        }
        timers.used = 0;
    }

    // vkAcquireNextImageKHR blocks the CPU until the presentation engine hands
    // back a swapchain image; under vsync/back-pressure that stall lands here (or
    // in submit/present below). Fold it into _lastGpuWaitMs so it's excluded from
    // the CPU frame-time figure rather than mislabeled as CPU work.
    const std::chrono::steady_clock::time_point acquireStart = std::chrono::steady_clock::now();
    VkResult acquireResult = VK_SUCCESS;
    {
        ASSISI_PROFILE_SCOPE("acquire");
        acquireResult = VKD.vkAcquireNextImageKHR(_device, _swapchain, UINT64_MAX, _imageAvailableSemaphores[slot],
                                                  VK_NULL_HANDLE, &_currentImageIndex);
    }
    _lastGpuWaitMs +=
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - acquireStart).count();
    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR)
    {
        // Swapchain is stale. A resize would recreate it via the window callback,
        // but a same-size stale event won't — so flag it and let the top of the
        // next BeginFrame rebuild unconditionally. Skip rendering this frame.
        _swapchainStale = true;
        return std::nullopt;
    }
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR)
    {
        Core::Log::Error("VulkanContext: vkAcquireNextImageKHR failed with VkResult {}",
                         static_cast<int32_t>(acquireResult));
        return std::nullopt;
    }

    _commandList->open();
    _commandList->beginTimerQuery(_timerQueries[slot]); // spans the whole frame; ended in EndFrame()

    // Latch the enable for the frame's duration. Flipping the checkbox mid-frame
    // would otherwise leave a BeginPassTimer without its End, or vice versa.
    _passTimingActive = _passTimingEnabled;
    _openPassTimer = kMaxTimedPasses;
    // Taken now rather than when the slot resolves, which is kFramesInFlight
    // frames later: the passes about to be recorded belong to this frame, and
    // this is the only moment that knows where this frame sits on the clock.
    //
    // Zero while nothing is recording, because a tick from before the capture
    // began sits before the trace's own origin and cannot be placed in it. The
    // first frames of a capture therefore have no GPU row, which is the honest
    // answer — their passes were timed against a clock the trace does not share.
    _passTimers[slot].frameBeginTicks = Chiara::IsRecording() ? Chiara::ReadTicks() : 0;
    if (!_passTimingActive)
    {
        _resolvedPassTimings.clear();
    }
    _commandList->setTextureState(_swapchainTextures[_currentImageIndex], nvrhi::AllSubresources,
                                  nvrhi::ResourceStates::RenderTarget);

    RenderFrame frame;
    frame.commandList = _commandList;
    frame.colorTexture = _swapchainTextures[_currentImageIndex];
    frame.depthTexture = _depthTexture;
    frame.framebuffer = _framebuffers[_currentImageIndex];
    frame.width = _swapchainExtent.width;
    frame.height = _swapchainExtent.height;
    return frame;
}

bool VulkanContext::BeginPassTimer(const char *name)
{
    if (!_passTimingActive || _commandList == nullptr)
    {
        return false;
    }

    const uint32_t slot = static_cast<uint32_t>(_frameCounter % kFramesInFlight);
    PassTimerSlot &timers = _passTimers[slot];

    if (_openPassTimer != kMaxTimedPasses)
    {
        // Nesting would time a range containing another render-pass break, so
        // the inner reading would be of the break rather than the work. Said
        // once: a nesting is a fact about the code and recurs every frame.
        if (!_passNestingWarned)
        {
            Core::Log::Warn("VulkanContext: pass timer '{}' opened inside '{}'; ignoring the inner one.", name,
                            timers.names[_openPassTimer]);
            _passNestingWarned = true;
        }
        return false;
    }
    if (timers.used >= kMaxTimedPasses)
    {
        if (!_passCapacityWarned)
        {
            Core::Log::Warn("VulkanContext: more than {} timed passes in a frame; the rest go unmeasured.",
                            kMaxTimedPasses);
            _passCapacityWarned = true;
        }
        return false;
    }

    _openPassTimer = timers.used;
    timers.names[timers.used] = name;
    _commandList->beginTimerQuery(timers.queries[timers.used]);
    return true;
}

void VulkanContext::EndPassTimer()
{
    if (!_passTimingActive || _commandList == nullptr || _openPassTimer == kMaxTimedPasses)
    {
        return;
    }

    const uint32_t slot = static_cast<uint32_t>(_frameCounter % kFramesInFlight);
    PassTimerSlot &timers = _passTimers[slot];

    _commandList->endTimerQuery(timers.queries[_openPassTimer]);
    ++timers.used;
    timers.pending = true;
    _openPassTimer = kMaxTimedPasses;
}

void VulkanContext::EmitGpuTrackSlices(std::uint64_t frameBeginTicks)
{
    // A zero stamp is a slot whose frame opened before the capture did. Its
    // ticks predate the session's origin, and a slice placed there is reported
    // as beginning before the trace began — which reads back as one enormous
    // negative duration rather than as the missing row it really is.
    if (_resolvedPassTimings.empty() || frameBeginTicks == 0 || !Chiara::IsRecording())
    {
        return;
    }
    if (_gpuTrack == nullptr)
    {
        // The name carries the caveat, because the row cannot. Every reader of a
        // trace takes a slice's left edge for where the work started, and here
        // only its width means anything.
        _gpuTrack = Chiara::RegisterTrack("gpu (durations, not aligned)");
        if (_gpuTrack == nullptr)
        {
            return; // recording has not begun; the next resolve tries again
        }
    }

    const double ticksPerMs = Chiara::TicksPerSecond() / 1000.0;

    // The passes go inside a slice that starts where their frame started, so the
    // row says which frame they belong to rather than leaving it to be inferred
    // from a left edge that means nothing on its own. That edge lines up with
    // the CPU's own Frame slice directly above it, which is the whole of the
    // answer to "which frame is this".
    //
    // Except when it cannot: a frame's passes laid end-to-end span the GPU's
    // whole cost for it, and on a GPU-bound frame that is longer than the wall
    // clock between one frame starting and the next. Anchored at the frame every
    // time, consecutive blocks then run into each other and the row is rejected
    // as overlapping — which is the honest shape of the problem, since a GPU
    // that has not finished a frame before the next begins is exactly what being
    // GPU-bound is. So the block starts at its frame or after the previous
    // block, whichever is later, and a saturated GPU shows as a row that lags
    // rather than as one that overlaps.
    const std::uint64_t blockBegin = std::max(frameBeginTicks, _gpuTrackEnd + Chiara::TrackLayout::GapTicks());
    Chiara::TrackLayout layout(blockBegin + Chiara::TrackLayout::GapTicks());
    for (const PassTiming &pass : _resolvedPassTimings)
    {
        const auto width =
            static_cast<std::uint64_t>(std::max(0.0, static_cast<double>(pass.milliseconds)) * ticksPerMs);
        Chiara::EmitScopeOn(_gpuTrack, pass.name, layout.Place(width), width);
    }
    // Emitted last and spanning them all, so nesting is by containment rather
    // than by the order the records happen to arrive in.
    _gpuTrackEnd = layout.End() + Chiara::TrackLayout::GapTicks();
    Chiara::EmitScopeOn(_gpuTrack, "frame", blockBegin, _gpuTrackEnd - blockBegin);
}

std::span<const VulkanContext::PassTiming> VulkanContext::GetPassTimings() const
{
    return _resolvedPassTimings;
}

void VulkanContext::EndFrame()
{
    // Same slot BeginFrame() used — _frameCounter isn't advanced until the end of
    // this function, and EndFrame() only runs when BeginFrame() returned a frame.
    const uint32_t slot = static_cast<uint32_t>(_frameCounter % kFramesInFlight);

    // Submit + present block the CPU on the graphics queue / presentation engine;
    // like the acquire above, that stall is idle-waiting on the GPU/display, not
    // CPU work, so time it and fold it into _lastGpuWaitMs. GC (below, after this
    // window) is genuine CPU work and stays counted.
    const std::chrono::steady_clock::time_point presentWaitStart = std::chrono::steady_clock::now();
    VkResult presentResult = VK_SUCCESS;
    {
        ASSISI_PROFILE_SCOPE("submit-present");

        // Three costs that move independently: closing the recording (nvrhi
        // resolves the frame's barriers here), handing it to the queue, and the
        // presentation engine's own pacing. A rise in the whole is only
        // actionable once it is attributed to one of them.
        {
            ASSISI_PROFILE_SCOPE("record-close");
            {
                ASSISI_PROFILE_SCOPE("end-timer-query");
                _commandList->endTimerQuery(_timerQueries[slot]); // paired with beginTimerQuery in BeginFrame()
            }
            {
                ASSISI_PROFILE_SCOPE("close");
                _commandList->close();
            }
        }

        {
            ASSISI_PROFILE_SCOPE("queue-submit");
            {
                ASSISI_PROFILE_SCOPE("queue-semaphores");
                _nvrhiDevice->queueWaitForSemaphore(nvrhi::CommandQueue::Graphics, _imageAvailableSemaphores[slot], 0);
                _nvrhiDevice->queueSignalSemaphore(nvrhi::CommandQueue::Graphics,
                                                   _renderFinishedSemaphores[_currentImageIndex], 0);
            }
            {
                ASSISI_PROFILE_SCOPE("execute-command-list");
                _nvrhiDevice->executeCommandList(_commandList);
            }
            {
                // Snapshot this submission's completion into the slot's query; the frame that
                // reuses this slot kFramesInFlight later waits on it in BeginFrame().
                ASSISI_PROFILE_SCOPE("frame-fence");
                _nvrhiDevice->setEventQuery(_frameQueries[slot], nvrhi::CommandQueue::Graphics);
                _frameQueryPending[slot] = true;
            }
        }

        {
            // `present` minus `queue-present` is the descriptor fill, so a
            // difference between the two is measurement overhead, not work.
            ASSISI_PROFILE_SCOPE("present");
            VkPresentInfoKHR presentInfo{};
            presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            presentInfo.waitSemaphoreCount = 1;
            presentInfo.pWaitSemaphores = &_renderFinishedSemaphores[_currentImageIndex];
            presentInfo.swapchainCount = 1;
            presentInfo.pSwapchains = &_swapchain;
            presentInfo.pImageIndices = &_currentImageIndex;
            {
                ASSISI_PROFILE_SCOPE("queue-present");
                presentResult = VKD.vkQueuePresentKHR(_graphicsQueue, &presentInfo);
            }
        }
    }
    _lastGpuWaitMs +=
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - presentWaitStart).count();
    // OUT_OF_DATE/SUBOPTIMAL are expected on resize; they're not errors here.
    // OUT_OF_DATE means the swapchain must be rebuilt — flag it so the next
    // BeginFrame does so even when no resize callback follows (same-size event).
    // SUBOPTIMAL still presents correctly, so we leave it be to avoid a rebuild
    // loop on drivers that report it persistently. Anything else is a real error.
    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR)
    {
        _swapchainStale = true;
    }
    else if (presentResult != VK_SUCCESS && presentResult != VK_SUBOPTIMAL_KHR)
    {
        Core::Log::Error("VulkanContext: vkQueuePresentKHR failed with VkResult {}",
                         static_cast<int32_t>(presentResult));
    }

    // Genuine main-thread CPU work: this releases every retired submit's resources,
    // so destroying large/numerous streaming allocations is paid here. Kept out of
    // _lastGpuWaitMs because it is CPU cost, not a GPU stall, and it is otherwise
    // invisible in a frame breakdown. Allocation churn caused several frames ago
    // is paid here, so the Chiara flows terminating near this slice name the cause.
    {
        ASSISI_PROFILE_SCOPE("gpu-gc");
        const std::chrono::steady_clock::time_point gcStart = std::chrono::steady_clock::now();
        _nvrhiDevice->runGarbageCollection();
        const double gcMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gcStart).count();
        ASSISI_PROFILE_COUNTER("render/gc-ms", gcMs);
    }
    ++_frameCounter;
}

void VulkanContext::CreateDebugMessenger()
{
    // The entry point is null when the debug-utils extension wasn't enabled —
    // the dispatcher only loads it if the instance advertised the extension.
    if (!_validating || !VKD.vkCreateDebugUtilsMessengerEXT)
    {
        return;
    }

    VkDebugUtilsMessengerCreateInfoEXT info = MakeDebugMessengerCreateInfo();
    if (VKD.vkCreateDebugUtilsMessengerEXT(_instance, &info, nullptr, &_debugMessenger) != VK_SUCCESS)
    {
        Core::Log::Warn("VulkanContext: vkCreateDebugUtilsMessengerEXT failed.");
    }
}

VulkanContext::~VulkanContext()
{
    // Guard each teardown on its own handle rather than gating everything on
    // _device: Create() can fail after the instance and surface exist but
    // before the device does, and those still need to be destroyed. VKD's
    // instance-level functions are loaded as soon as _instance is created.
    if (_device != VK_NULL_HANDLE)
    {
        VKD.vkDeviceWaitIdle(_device);

        _commandList = nullptr;
        for (nvrhi::EventQueryHandle &query : _frameQueries)
            query = nullptr;
        for (nvrhi::TimerQueryHandle &query : _timerQueries)
            query = nullptr;
        for (PassTimerSlot &timers : _passTimers)
        {
            for (nvrhi::TimerQueryHandle &query : timers.queries)
                query = nullptr;
        }
        DestroySwapchainResources(); // also frees the per-image render-finished semaphores
        _nvrhiDevice = nullptr;
        _nvrhiDeviceHandle = nullptr;

        for (VkSemaphore &semaphore : _imageAvailableSemaphores)
        {
            if (semaphore != VK_NULL_HANDLE)
                VKD.vkDestroySemaphore(_device, semaphore, nullptr);
        }

        if (_swapchain != VK_NULL_HANDLE)
            VKD.vkDestroySwapchainKHR(_device, _swapchain, nullptr);
        VKD.vkDestroyDevice(_device, nullptr);
    }

    if (_surface != VK_NULL_HANDLE)
        VKD.vkDestroySurfaceKHR(_instance, _surface, nullptr);

    if (_debugMessenger != VK_NULL_HANDLE)
        VKD.vkDestroyDebugUtilsMessengerEXT(_instance, _debugMessenger, nullptr);

    if (_instance != VK_NULL_HANDLE)
        VKD.vkDestroyInstance(_instance, nullptr);
}

} // namespace Assisi::Render::Vulkan
