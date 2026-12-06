export module vge:pipeline;

import std;
import vulkan;
import :context;

export namespace vge {

inline std::vector<std::uint32_t> loadSpirvFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error(std::format("Failed to open SPIR-V shader file: {}", path.string()));
    }
    const auto byteSize = static_cast<std::size_t>(file.tellg());
    if (byteSize == 0 || (byteSize % sizeof(std::uint32_t)) != 0) {
        throw std::runtime_error(std::format("Invalid SPIR-V file size ({} bytes): {}", byteSize, path.string()));
    }

    std::vector<std::uint32_t> code(byteSize / sizeof(std::uint32_t));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(byteSize));
    return code;
}

class ShaderModule {
public:
    ShaderModule() = default;

    ShaderModule(const Context& ctx, std::span<const std::uint32_t> spirv) {
        vk::ShaderModuleCreateInfo info{
            .codeSize = spirv.size_bytes(),
            .pCode = spirv.data(),
        };
        m_module = vk::raii::ShaderModule(ctx.device(), info);
    }

    static ShaderModule fromFile(const Context& ctx, const std::filesystem::path& path) {
        auto code = loadSpirvFile(path);
        return ShaderModule(ctx, code);
    }

    vk::ShaderModule handle() const noexcept { return *m_module; }

private:
    vk::raii::ShaderModule m_module{nullptr};
};

class Pipeline {
public:
    Pipeline() = default;

    Pipeline(vk::raii::PipelineLayout layout, vk::raii::Pipeline pipeline, vk::PipelineBindPoint bindPoint)
        : m_layout(std::move(layout))
        , m_pipeline(std::move(pipeline))
        , m_bindPoint(bindPoint) {}

    vk::Pipeline handle() const noexcept { return *m_pipeline; }
    vk::PipelineLayout layout() const noexcept { return *m_layout; }
    vk::PipelineBindPoint bindPoint() const noexcept { return m_bindPoint; }

    void bind(const vk::raii::CommandBuffer& cmd) const {
        cmd.bindPipeline(m_bindPoint, *m_pipeline);
    }

    void bindDescriptorSet(
        const vk::raii::CommandBuffer& cmd,
        vk::DescriptorSet set,
        std::uint32_t firstSet = 0
    ) const {
        cmd.bindDescriptorSets(m_bindPoint, *m_layout, firstSet, set, nullptr);
    }

    template <typename T>
    void pushConstants(
        const vk::raii::CommandBuffer& cmd,
        vk::ShaderStageFlags stages,
        const T& data,
        std::uint32_t offset = 0
    ) const {
        cmd.pushConstants<T>(*m_layout, stages, offset, data);
    }

private:
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    vk::PipelineBindPoint m_bindPoint = vk::PipelineBindPoint::eGraphics;
};

enum class BlendMode {
    None,
    Alpha,
    Additive,
};

class GraphicsPipelineBuilder {
public:
    GraphicsPipelineBuilder& setShaders(const ShaderModule& vertex, const ShaderModule& fragment) {
        m_vertShader = vertex.handle();
        m_fragShader = fragment.handle();
        return *this;
    }

    GraphicsPipelineBuilder& setVertexShaderOnly(const ShaderModule& vertex) {
        m_vertShader = vertex.handle();
        m_fragShader = nullptr;
        return *this;
    }

    GraphicsPipelineBuilder& setDepthBias(float constantFactor, float slopeFactor) {
        m_depthBiasEnable = true;
        m_depthBiasConstant = constantFactor;
        m_depthBiasSlope = slopeFactor;
        return *this;
    }

    GraphicsPipelineBuilder& setVertexInput(
        std::vector<vk::VertexInputBindingDescription> bindings,
        std::vector<vk::VertexInputAttributeDescription> attributes
    ) {
        m_vertexBindings = std::move(bindings);
        m_vertexAttributes = std::move(attributes);
        return *this;
    }

    template <typename VertexT>
    GraphicsPipelineBuilder& setVertexType() {
        m_vertexBindings = {VertexT::bindingDescription()};
        m_vertexAttributes = VertexT::attributeDescriptions();
        return *this;
    }

    GraphicsPipelineBuilder& setTopology(vk::PrimitiveTopology topology) {
        m_topology = topology;
        return *this;
    }

    GraphicsPipelineBuilder& setPolygonMode(vk::PolygonMode mode) {
        m_polygonMode = mode;
        return *this;
    }

    GraphicsPipelineBuilder& setCullMode(vk::CullModeFlags cullMode, vk::FrontFace frontFace = vk::FrontFace::eCounterClockwise) {
        m_cullMode = cullMode;
        m_frontFace = frontFace;
        return *this;
    }

    GraphicsPipelineBuilder& setDepthTest(bool enableTest, bool enableWrite, vk::CompareOp compareOp = vk::CompareOp::eLess) {
        m_depthTestEnable = enableTest;
        m_depthWriteEnable = enableWrite;
        m_depthCompareOp = compareOp;
        return *this;
    }

    GraphicsPipelineBuilder& setBlending(BlendMode mode) {
        m_blendMode = mode;
        return *this;
    }

    GraphicsPipelineBuilder& setColorFormats(std::vector<vk::Format> formats) {
        m_colorFormats = std::move(formats);
        return *this;
    }

    GraphicsPipelineBuilder& setColorFormat(vk::Format format) {
        m_colorFormats = {format};
        return *this;
    }

    GraphicsPipelineBuilder& setDepthFormat(vk::Format format) {
        m_depthFormat = format;
        return *this;
    }

    GraphicsPipelineBuilder& setDescriptorSetLayouts(std::vector<vk::DescriptorSetLayout> layouts) {
        m_descriptorSetLayouts = std::move(layouts);
        return *this;
    }

    GraphicsPipelineBuilder& addPushConstantRange(vk::ShaderStageFlags stages, std::uint32_t size, std::uint32_t offset = 0) {
        m_pushConstantRanges.push_back(vk::PushConstantRange{
            .stageFlags = stages,
            .offset = offset,
            .size = size,
        });
        return *this;
    }

    Pipeline build(const Context& ctx) const {
        if (!m_vertShader) {
            throw std::runtime_error("GraphicsPipelineBuilder requires at least a vertex shader");
        }

        vk::PipelineLayoutCreateInfo layoutInfo{
            .setLayoutCount = static_cast<std::uint32_t>(m_descriptorSetLayouts.size()),
            .pSetLayouts = m_descriptorSetLayouts.data(),
            .pushConstantRangeCount = static_cast<std::uint32_t>(m_pushConstantRanges.size()),
            .pPushConstantRanges = m_pushConstantRanges.data(),
        };
        vk::raii::PipelineLayout pipelineLayout(ctx.device(), layoutInfo);

        std::vector<vk::PipelineShaderStageCreateInfo> shaderStages;
        shaderStages.push_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex,
            .module = m_vertShader,
            .pName = "main",
        });
        if (m_fragShader) {
            shaderStages.push_back(vk::PipelineShaderStageCreateInfo{
                .stage = vk::ShaderStageFlagBits::eFragment,
                .module = m_fragShader,
                .pName = "main",
            });
        }

        vk::PipelineVertexInputStateCreateInfo vertexInput{
            .vertexBindingDescriptionCount = static_cast<std::uint32_t>(m_vertexBindings.size()),
            .pVertexBindingDescriptions = m_vertexBindings.data(),
            .vertexAttributeDescriptionCount = static_cast<std::uint32_t>(m_vertexAttributes.size()),
            .pVertexAttributeDescriptions = m_vertexAttributes.data(),
        };

        vk::PipelineInputAssemblyStateCreateInfo inputAssembly{
            .topology = m_topology,
            .primitiveRestartEnable = vk::False,
        };

        vk::PipelineViewportStateCreateInfo viewportState{
            .viewportCount = 1,
            .scissorCount = 1,
        };

        vk::PipelineRasterizationStateCreateInfo rasterizer{
            .depthClampEnable = vk::False,
            .rasterizerDiscardEnable = vk::False,
            .polygonMode = m_polygonMode,
            .cullMode = m_cullMode,
            .frontFace = m_frontFace,
            .depthBiasEnable = m_depthBiasEnable ? vk::True : vk::False,
            .depthBiasConstantFactor = m_depthBiasConstant,
            .depthBiasClamp = 0.0f,
            .depthBiasSlopeFactor = m_depthBiasSlope,
            .lineWidth = 1.0f,
        };

        vk::PipelineMultisampleStateCreateInfo multisampling{
            .rasterizationSamples = vk::SampleCountFlagBits::e1,
            .sampleShadingEnable = vk::False,
        };

        vk::PipelineDepthStencilStateCreateInfo depthStencil{
            .depthTestEnable = m_depthTestEnable ? vk::True : vk::False,
            .depthWriteEnable = m_depthWriteEnable ? vk::True : vk::False,
            .depthCompareOp = m_depthCompareOp,
            .depthBoundsTestEnable = vk::False,
            .stencilTestEnable = vk::False,
        };

        vk::PipelineColorBlendAttachmentState blendAttachment{
            .blendEnable = m_blendMode != BlendMode::None ? vk::True : vk::False,
            .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                              vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
        };

        if (m_blendMode == BlendMode::Alpha) {
            blendAttachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
            blendAttachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
            blendAttachment.colorBlendOp = vk::BlendOp::eAdd;
            blendAttachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
            blendAttachment.dstAlphaBlendFactor = vk::BlendFactor::eZero;
            blendAttachment.alphaBlendOp = vk::BlendOp::eAdd;
        } else if (m_blendMode == BlendMode::Additive) {
            blendAttachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
            blendAttachment.dstColorBlendFactor = vk::BlendFactor::eOne;
            blendAttachment.colorBlendOp = vk::BlendOp::eAdd;
            blendAttachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
            blendAttachment.dstAlphaBlendFactor = vk::BlendFactor::eZero;
            blendAttachment.alphaBlendOp = vk::BlendOp::eAdd;
        }

        std::vector<vk::PipelineColorBlendAttachmentState> blendAttachments(
            std::max<std::size_t>(1, m_colorFormats.size()),
            blendAttachment
        );

        vk::PipelineColorBlendStateCreateInfo colorBlending{
            .logicOpEnable = vk::False,
            .attachmentCount = static_cast<std::uint32_t>(m_colorFormats.size()),
            .pAttachments = m_colorFormats.empty() ? nullptr : blendAttachments.data(),
        };

        const std::array dynamicStates{
            vk::DynamicState::eViewport,
            vk::DynamicState::eScissor,
        };
        vk::PipelineDynamicStateCreateInfo dynamicState{
            .dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size()),
            .pDynamicStates = dynamicStates.data(),
        };

        // Vulkan 1.3 Dynamic Rendering: attach vk::PipelineRenderingCreateInfo via StructureChain
        vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> pipelineChain{
            vk::GraphicsPipelineCreateInfo{
                .stageCount = static_cast<std::uint32_t>(shaderStages.size()),
                .pStages = shaderStages.data(),
                .pVertexInputState = &vertexInput,
                .pInputAssemblyState = &inputAssembly,
                .pViewportState = &viewportState,
                .pRasterizationState = &rasterizer,
                .pMultisampleState = &multisampling,
                .pDepthStencilState = &depthStencil,
                .pColorBlendState = &colorBlending,
                .pDynamicState = &dynamicState,
                .layout = *pipelineLayout,
                .renderPass = nullptr,
                .subpass = 0,
            },
            vk::PipelineRenderingCreateInfo{
                .colorAttachmentCount = static_cast<std::uint32_t>(m_colorFormats.size()),
                .pColorAttachmentFormats = m_colorFormats.data(),
                .depthAttachmentFormat = m_depthFormat,
            },
        };

        vk::raii::Pipeline pipeline(ctx.device(), nullptr, pipelineChain.get<vk::GraphicsPipelineCreateInfo>());
        return Pipeline(std::move(pipelineLayout), std::move(pipeline), vk::PipelineBindPoint::eGraphics);
    }

private:
    vk::ShaderModule m_vertShader{};
    vk::ShaderModule m_fragShader{};

    std::vector<vk::VertexInputBindingDescription> m_vertexBindings;
    std::vector<vk::VertexInputAttributeDescription> m_vertexAttributes;
    std::vector<vk::Format> m_colorFormats;
    vk::Format m_depthFormat = vk::Format::eUndefined;

    std::vector<vk::DescriptorSetLayout> m_descriptorSetLayouts;
    std::vector<vk::PushConstantRange> m_pushConstantRanges;

    vk::PrimitiveTopology m_topology = vk::PrimitiveTopology::eTriangleList;
    vk::PolygonMode m_polygonMode = vk::PolygonMode::eFill;
    vk::CullModeFlags m_cullMode = vk::CullModeFlagBits::eBack;
    vk::FrontFace m_frontFace = vk::FrontFace::eCounterClockwise;
    bool m_depthTestEnable = true;
    bool m_depthWriteEnable = true;
    vk::CompareOp m_depthCompareOp = vk::CompareOp::eLess;
    bool m_depthBiasEnable = false;
    float m_depthBiasConstant = 0.0f;
    float m_depthBiasSlope = 0.0f;
    BlendMode m_blendMode = BlendMode::None;
};

class ComputePipelineBuilder {
public:
    ComputePipelineBuilder& setShader(const ShaderModule& computeShader) {
        m_computeShader = computeShader.handle();
        return *this;
    }

    ComputePipelineBuilder& setDescriptorSetLayouts(std::vector<vk::DescriptorSetLayout> layouts) {
        m_descriptorSetLayouts = std::move(layouts);
        return *this;
    }

    ComputePipelineBuilder& addPushConstantRange(std::uint32_t size, std::uint32_t offset = 0) {
        m_pushConstantRanges.push_back(vk::PushConstantRange{
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
            .offset = offset,
            .size = size,
        });
        return *this;
    }

    Pipeline build(const Context& ctx) const {
        if (!m_computeShader) {
            throw std::runtime_error("ComputePipelineBuilder requires a compute shader");
        }
        vk::PipelineLayoutCreateInfo layoutInfo{
            .setLayoutCount = static_cast<std::uint32_t>(m_descriptorSetLayouts.size()),
            .pSetLayouts = m_descriptorSetLayouts.data(),
            .pushConstantRangeCount = static_cast<std::uint32_t>(m_pushConstantRanges.size()),
            .pPushConstantRanges = m_pushConstantRanges.data(),
        };
        vk::raii::PipelineLayout pipelineLayout(ctx.device(), layoutInfo);

        vk::ComputePipelineCreateInfo info{
            .stage = vk::PipelineShaderStageCreateInfo{
                .stage = vk::ShaderStageFlagBits::eCompute,
                .module = m_computeShader,
                .pName = "main",
            },
            .layout = *pipelineLayout,
        };
        vk::raii::Pipeline pipeline(ctx.device(), nullptr, info);
        return Pipeline(std::move(pipelineLayout), std::move(pipeline), vk::PipelineBindPoint::eCompute);
    }

private:
    vk::ShaderModule m_computeShader{};
    std::vector<vk::DescriptorSetLayout> m_descriptorSetLayouts;
    std::vector<vk::PushConstantRange> m_pushConstantRanges;
};

} // namespace vge
