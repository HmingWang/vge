export module vge:context;

import std;
import vulkan;
import :window;

export namespace vge {

struct ContextConfig {
    std::string appName = "VGE Application";
    std::uint32_t appVersion = vk::makeApiVersion(0, 1, 0, 0);
    bool enableValidation =
#ifdef NDEBUG
        false;
#else
        true;
#endif
    std::vector<const char*> extraDeviceExtensions{};
};

struct QueueFamilyIndices {
    std::optional<std::uint32_t> graphics;
    std::optional<std::uint32_t> present;

    bool isComplete() const noexcept {
        return graphics.has_value() && present.has_value();
    }
};

class Context {
public:
    Context(const Window& window, const ContextConfig& config = {})
        : m_validationEnabled(config.enableValidation) {
        createInstance(config);
        setupDebugMessenger();
        m_surface = window.createSurface(m_instance);
        pickPhysicalDevice(config);
        createLogicalDevice(config);
        createImmediateCommandPool();
    }

    ~Context() {
        if (*m_device) {
            m_device.waitIdle();
        }
    }

    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
    Context(Context&&) = delete;
    Context& operator=(Context&&) = delete;

    const vk::raii::Context& vkContext() const noexcept { return m_vkContext; }
    const vk::raii::Instance& instance() const noexcept { return m_instance; }
    const vk::raii::SurfaceKHR& surface() const noexcept { return m_surface; }
    const vk::raii::PhysicalDevice& physicalDevice() const noexcept { return m_physicalDevice; }
    const vk::raii::Device& device() const noexcept { return m_device; }
    const vk::raii::Queue& graphicsQueue() const noexcept { return m_graphicsQueue; }
    const vk::raii::Queue& presentQueue() const noexcept { return m_presentQueue; }

    std::uint32_t graphicsQueueFamily() const noexcept { return *m_queueFamilies.graphics; }
    std::uint32_t presentQueueFamily() const noexcept { return *m_queueFamilies.present; }
    const vk::PhysicalDeviceProperties& deviceProperties() const noexcept { return m_deviceProperties; }

    void waitIdle() const { m_device.waitIdle(); }

    std::uint32_t findMemoryType(std::uint32_t typeFilter, vk::MemoryPropertyFlags properties) const {
        const auto memProps = m_physicalDevice.getMemoryProperties();
        for (std::uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
            if ((typeFilter & (1u << i)) &&
                (memProps.memoryTypes[i].propertyFlags & properties) == properties) {
                return i;
            }
        }
        throw std::runtime_error("Failed to find suitable Vulkan memory type");
    }

    vk::Format findSupportedFormat(
        std::span<const vk::Format> candidates,
        vk::ImageTiling tiling,
        vk::FormatFeatureFlags features
    ) const {
        for (vk::Format format : candidates) {
            const auto props = m_physicalDevice.getFormatProperties(format);
            if (tiling == vk::ImageTiling::eLinear && (props.linearTilingFeatures & features) == features) {
                return format;
            }
            if (tiling == vk::ImageTiling::eOptimal && (props.optimalTilingFeatures & features) == features) {
                return format;
            }
        }
        throw std::runtime_error("Failed to find supported Vulkan image format");
    }

    vk::Format findDepthFormat() const {
        static constexpr std::array candidates{
            vk::Format::eD32Sfloat,
            vk::Format::eD32SfloatS8Uint,
            vk::Format::eD24UnormS8Uint
        };
        return findSupportedFormat(
            candidates,
            vk::ImageTiling::eOptimal,
            vk::FormatFeatureFlagBits::eDepthStencilAttachment
        );
    }

    // Synchronously records and executes a one-time command buffer (for staging uploads, layout transitions, etc.)
    template <typename RecordFn>
    void immediateSubmit(RecordFn&& recordFn) const {
        vk::CommandBufferAllocateInfo allocInfo{
            .commandPool = *m_immediatePool,
            .level = vk::CommandBufferLevel::ePrimary,
            .commandBufferCount = 1,
        };
        auto cmdBuffers = m_device.allocateCommandBuffers(allocInfo);
        auto& cmd = cmdBuffers.front();

        cmd.begin(vk::CommandBufferBeginInfo{
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
        });
        std::forward<RecordFn>(recordFn)(cmd);
        cmd.end();

        vk::CommandBufferSubmitInfo cmdSubmitInfo{
            .commandBuffer = *cmd,
        };
        vk::SubmitInfo2 submitInfo{
            .commandBufferInfoCount = 1,
            .pCommandBufferInfos = &cmdSubmitInfo,
        };

        vk::raii::Fence fence(m_device, vk::FenceCreateInfo{});
        m_graphicsQueue.submit2(submitInfo, *fence);
        (void)m_device.waitForFences(*fence, vk::True, std::numeric_limits<std::uint64_t>::max());
    }

private:
    static constexpr const char* kValidationLayerName = "VK_LAYER_KHRONOS_validation";
    static constexpr const char* kPortabilitySubsetExtensionName = "VK_KHR_portability_subset";
    static constexpr const char* kDynamicRenderingExtensionName = "VK_KHR_dynamic_rendering";

    static vk::Bool32 debugCallback(
        vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
        vk::DebugUtilsMessageTypeFlagsEXT,
        const vk::DebugUtilsMessengerCallbackDataEXT* callbackData,
        void*
    ) {
        if (severity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
            std::println(std::cerr, "[Vulkan] {}", callbackData->pMessage);
        }
        return vk::False;
    }

    bool isLayerAvailable(std::string_view name) const {
        const auto layers = m_vkContext.enumerateInstanceLayerProperties();
        return std::ranges::any_of(layers, [&](const vk::LayerProperties& p) {
            return std::string_view(p.layerName.data()) == name;
        });
    }

    bool isInstanceExtensionAvailable(std::string_view name) const {
        const auto exts = m_vkContext.enumerateInstanceExtensionProperties();
        return std::ranges::any_of(exts, [&](const vk::ExtensionProperties& e) {
            return std::string_view(e.extensionName.data()) == name;
        });
    }

    void createInstance(const ContextConfig& config) {
        vk::ApplicationInfo appInfo{
            .pApplicationName = config.appName.c_str(),
            .applicationVersion = config.appVersion,
            .pEngineName = "VGE",
            .engineVersion = vk::makeApiVersion(0, 1, 0, 0),
            .apiVersion = vk::ApiVersion13,
        };

        std::vector<const char*> extensions = Window::requiredVulkanExtensions();
        std::vector<const char*> layers;

        if (m_validationEnabled) {
            if (isLayerAvailable(kValidationLayerName)) {
                layers.push_back(kValidationLayerName);
                if (isInstanceExtensionAvailable(vk::EXTDebugUtilsExtensionName)) {
                    extensions.push_back(vk::EXTDebugUtilsExtensionName);
                    m_debugUtilsEnabled = true;
                }
            } else {
                std::println(std::cerr, "[VGE] Validation layer '{}' not available, continuing without it.", kValidationLayerName);
                m_validationEnabled = false;
            }
        }

        vk::InstanceCreateFlags instanceFlags{};
        if (isInstanceExtensionAvailable(vk::KHRPortabilityEnumerationExtensionName)) {
            extensions.push_back(vk::KHRPortabilityEnumerationExtensionName);
            instanceFlags |= vk::InstanceCreateFlagBits::eEnumeratePortabilityKHR;
        }

        vk::InstanceCreateInfo createInfo{
            .flags = instanceFlags,
            .pApplicationInfo = &appInfo,
            .enabledLayerCount = static_cast<std::uint32_t>(layers.size()),
            .ppEnabledLayerNames = layers.data(),
            .enabledExtensionCount = static_cast<std::uint32_t>(extensions.size()),
            .ppEnabledExtensionNames = extensions.data(),
        };

        m_instance = vk::raii::Instance(m_vkContext, createInfo);
    }

    void setupDebugMessenger() {
        if (!m_debugUtilsEnabled) return;

        vk::DebugUtilsMessengerCreateInfoEXT createInfo{
            .messageSeverity = vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
                               vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
            .messageType = vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
                           vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation |
                           vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance,
            .pfnUserCallback = &Context::debugCallback,
        };
        m_debugMessenger = vk::raii::DebugUtilsMessengerEXT(m_instance, createInfo);
    }

    QueueFamilyIndices findQueueFamilies(const vk::raii::PhysicalDevice& phys) const {
        QueueFamilyIndices indices;
        const auto families = phys.getQueueFamilyProperties();
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(families.size()); ++i) {
            if (families[i].queueFlags & vk::QueueFlagBits::eGraphics) {
                indices.graphics = i;
            }
            if (phys.getSurfaceSupportKHR(i, *m_surface)) {
                indices.present = i;
            }
            if (indices.isComplete() && indices.graphics == indices.present) {
                break;
            }
        }
        return indices;
    }

    bool hasDeviceExtension(const vk::raii::PhysicalDevice& phys, std::string_view name) const {
        const auto exts = phys.enumerateDeviceExtensionProperties();
        return std::ranges::any_of(exts, [&](const vk::ExtensionProperties& e) {
            return std::string_view(e.extensionName.data()) == name;
        });
    }

    int scorePhysicalDevice(const vk::raii::PhysicalDevice& phys, const ContextConfig& config) const {
        const auto props = phys.getProperties();
        if (props.apiVersion < vk::ApiVersion13) {
            return -1;
        }

        const auto families = findQueueFamilies(phys);
        if (!families.isComplete()) {
            return -1;
        }

        if (!hasDeviceExtension(phys, vk::KHRSwapchainExtensionName)) {
            return -1;
        }
        for (const char* ext : config.extraDeviceExtensions) {
            if (!hasDeviceExtension(phys, ext)) {
                return -1;
            }
        }

        if (phys.getSurfaceFormatsKHR(*m_surface).empty() ||
            phys.getSurfacePresentModesKHR(*m_surface).empty()) {
            return -1;
        }

        const auto featuresChain = phys.getFeatures2<
            vk::PhysicalDeviceFeatures2,
            vk::PhysicalDeviceVulkan13Features
        >();
        const auto& v13 = featuresChain.get<vk::PhysicalDeviceVulkan13Features>();
        if (!v13.dynamicRendering || !v13.synchronization2) {
            return -1;
        }

        int score = 100;
        if (props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu) {
            score += 1000;
        } else if (props.deviceType == vk::PhysicalDeviceType::eIntegratedGpu) {
            score += 500;
        }
        return score;
    }

    void pickPhysicalDevice(const ContextConfig& config) {
        auto devices = m_instance.enumeratePhysicalDevices();
        if (devices.empty()) {
            throw std::runtime_error("No Vulkan-capable GPU found");
        }

        int bestScore = -1;
        std::size_t bestIdx = 0;
        for (std::size_t i = 0; i < devices.size(); ++i) {
            const int score = scorePhysicalDevice(devices[i], config);
            if (score > bestScore) {
                bestScore = score;
                bestIdx = i;
            }
        }

        if (bestScore < 0) {
            throw std::runtime_error("No GPU supports Vulkan 1.3 (Dynamic Rendering + Synchronization2) and Swapchain");
        }

        m_physicalDevice = std::move(devices[bestIdx]);
        m_queueFamilies = findQueueFamilies(m_physicalDevice);
        m_deviceProperties = m_physicalDevice.getProperties();
        std::println("[VGE] Selected GPU: {} (Vulkan {}.{}.{})",
            m_deviceProperties.deviceName.data(),
            vk::apiVersionMajor(m_deviceProperties.apiVersion),
            vk::apiVersionMinor(m_deviceProperties.apiVersion),
            vk::apiVersionPatch(m_deviceProperties.apiVersion));
    }

    void createLogicalDevice(const ContextConfig& config) {
        std::set<std::uint32_t> uniqueFamilies{
            *m_queueFamilies.graphics,
            *m_queueFamilies.present
        };

        const float queuePriority = 1.0f;
        std::vector<vk::DeviceQueueCreateInfo> queueCreateInfos;
        for (std::uint32_t family : uniqueFamilies) {
            queueCreateInfos.push_back(vk::DeviceQueueCreateInfo{
                .queueFamilyIndex = family,
                .queueCount = 1,
                .pQueuePriorities = &queuePriority,
            });
        }

        std::vector<const char*> deviceExtensions = {
            vk::KHRSwapchainExtensionName,
        };
        for (const char* ext : config.extraDeviceExtensions) {
            deviceExtensions.push_back(ext);
        }
        // Required on macOS / MoltenVK when supported
        if (hasDeviceExtension(m_physicalDevice, kPortabilitySubsetExtensionName)) {
            deviceExtensions.push_back(kPortabilitySubsetExtensionName);
        }
        // Enable VK_KHR_dynamic_rendering when advertised (required by ImGui Vulkan Dynamic Rendering backend)
        if (hasDeviceExtension(m_physicalDevice, kDynamicRenderingExtensionName)) {
            deviceExtensions.push_back(kDynamicRenderingExtensionName);
        }

        const auto supportedFeatures = m_physicalDevice.getFeatures();
        vk::PhysicalDeviceFeatures enabledFeatures{
            .fillModeNonSolid = supportedFeatures.fillModeNonSolid,
            .samplerAnisotropy = supportedFeatures.samplerAnisotropy,
        };

        vk::StructureChain<
            vk::DeviceCreateInfo,
            vk::PhysicalDeviceVulkan13Features
        > deviceCreateChain{
            vk::DeviceCreateInfo{
                .queueCreateInfoCount = static_cast<std::uint32_t>(queueCreateInfos.size()),
                .pQueueCreateInfos = queueCreateInfos.data(),
                .enabledExtensionCount = static_cast<std::uint32_t>(deviceExtensions.size()),
                .ppEnabledExtensionNames = deviceExtensions.data(),
                .pEnabledFeatures = &enabledFeatures,
            },
            vk::PhysicalDeviceVulkan13Features{
                .synchronization2 = vk::True,
                .dynamicRendering = vk::True,
            }
        };

        m_device = vk::raii::Device(m_physicalDevice, deviceCreateChain.get<vk::DeviceCreateInfo>());
        m_graphicsQueue = vk::raii::Queue(m_device, *m_queueFamilies.graphics, 0);
        m_presentQueue = vk::raii::Queue(m_device, *m_queueFamilies.present, 0);
    }

    void createImmediateCommandPool() {
        vk::CommandPoolCreateInfo poolInfo{
            .flags = vk::CommandPoolCreateFlagBits::eTransient |
                     vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
            .queueFamilyIndex = *m_queueFamilies.graphics,
        };
        m_immediatePool = vk::raii::CommandPool(m_device, poolInfo);
    }

    bool m_validationEnabled = false;
    bool m_debugUtilsEnabled = false;

    vk::raii::Context m_vkContext{};
    vk::raii::Instance m_instance{nullptr};
    vk::raii::DebugUtilsMessengerEXT m_debugMessenger{nullptr};
    vk::raii::SurfaceKHR m_surface{nullptr};
    vk::raii::PhysicalDevice m_physicalDevice{nullptr};
    vk::raii::Device m_device{nullptr};
    vk::raii::Queue m_graphicsQueue{nullptr};
    vk::raii::Queue m_presentQueue{nullptr};
    vk::raii::CommandPool m_immediatePool{nullptr};

    QueueFamilyIndices m_queueFamilies{};
    vk::PhysicalDeviceProperties m_deviceProperties{};
};

} // namespace vge
