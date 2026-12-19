#include "RHI/DynamicRHI.h"

#define NOMINMAX
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan_raii.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace GlareEngine::RHI
{
namespace
{
    namespace raii = vk::raii;
    using Layout = vk::ImageLayout;
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    using Aspect = vk::ImageAspectFlagBits;
    constexpr vk::Format DepthFormat = vk::Format::eD32Sfloat;
    constexpr uint32_t VertexConstantBytes = sizeof(float) * 16;

    struct VulkanBuffer final : Buffer
    {
        raii::DeviceMemory Memory{ nullptr };
        raii::Buffer Handle{ nullptr };
    };

    struct Image
    {
        raii::DeviceMemory Memory{ nullptr };
        raii::Image Handle{ nullptr };
        raii::ImageView View{ nullptr };
    };

    struct VulkanTexture final : Texture
    {
        Image Resource;
        raii::DescriptorSet Set{ nullptr };
    };

    struct VulkanPipeline final : GraphicsPipeline
    {
        raii::Pipeline Handle{ nullptr };
    };

    struct Frame
    {
        raii::CommandBuffer Commands{ nullptr };
        raii::Fence Completed{ nullptr };
        raii::Semaphore Acquired{ nullptr };
        Image Depth;
    };

    struct BackBuffer
    {
        vk::Image Handle;
        raii::ImageView View;
        // The presentation engine may still be waiting after the submit fence signals.
        // Reuse this semaphore only after acquiring the same image again.
        raii::Semaphore Rendered;
    };

    class VulkanRHI final : public DynamicRHI, private CommandContext
    {
    public:
        ~VulkanRHI() override
        {
            if (*m_Device)
            {
                // Device loss must not throw during stack unwinding.
                m_Device.getDispatcher()->vkDeviceWaitIdle(static_cast<VkDevice>(*m_Device));
            }
        }

        void Initialize(const ViewportDesc& desc) override;
        void Resize(uint32_t width, uint32_t height) override;
        void WaitIdle() override { m_Device.waitIdle(); }
        std::unique_ptr<Buffer> CreateBuffer(BufferUsage usage, std::span<const uint8_t> data) override;
        std::unique_ptr<Texture> CreateTexture(uint32_t width, uint32_t height, std::span<const uint8_t> rgba) override;
        std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
        CommandContext* BeginFrame(const float clearColor[4]) override;
        void Present() override;

    private:
        void SelectAdapter();
        void CreateLayout();
        raii::DeviceMemory Allocate(vk::MemoryRequirements requirements, vk::MemoryPropertyFlags properties);
        std::unique_ptr<VulkanBuffer> UploadBuffer(vk::BufferUsageFlags flags, std::span<const uint8_t> data);
        Image CreateImage(vk::Extent2D extent, vk::Format format, vk::ImageUsageFlags usage, Aspect aspect);
        raii::ShaderModule CreateShader(std::span<const uint8_t> bytes);

        void SetPipeline(GraphicsPipeline& pipeline) override;
        void SetVertexBuffer(Buffer& vertices) override;
        void SetIndexBuffer(Buffer& indices) override;
        void SetTexture(Texture& texture) override;
        void SetConstants(std::span<const float> values) override;
        void DrawIndexed(uint32_t count, uint32_t firstIndex) override;

        // Context dynamically loads the Vulkan loader only for this backend.
        raii::Context m_Context;
        raii::Instance m_Instance{ nullptr };
        raii::SurfaceKHR m_Surface{ nullptr };
        raii::PhysicalDevice m_Adapter{ nullptr };
        uint32_t m_MaxTextureDimension = 0;
        uint32_t m_Family = 0;
        raii::Device m_Device{ nullptr };
        raii::Queue m_Queue{ nullptr };
        raii::CommandPool m_Pool{ nullptr };
        raii::DescriptorSetLayout m_SetLayout{ nullptr };
        raii::DescriptorPool m_Descriptors{ nullptr };
        raii::Sampler m_Sampler{ nullptr };
        raii::PipelineLayout m_PipelineLayout{ nullptr };

        vk::SurfaceFormatKHR m_Format;
        vk::PresentModeKHR m_Mode = vk::PresentModeKHR::eFifo;
        vk::Extent2D m_Extent;
        raii::SwapchainKHR m_Swapchain{ nullptr };
        std::vector<BackBuffer> m_Images;
        std::array<Frame, 2> m_Frames;
        size_t m_FrameIndex = 0;
        uint32_t m_ImageIndex = 0;
        bool m_Recreate = false;
    };

    void VulkanRHI::SelectAdapter()
    {
        for (const auto& adapter : m_Instance.enumeratePhysicalDevices())
        {
            const auto properties = adapter.getProperties();
            if (properties.apiVersion < VK_API_VERSION_1_3)
                continue;
            if (!(adapter.getFormatProperties(DepthFormat).optimalTilingFeatures & vk::FormatFeatureFlagBits::eDepthStencilAttachment))
                continue;
            const auto chain = adapter.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan13Features>();
            const auto& features = chain.get<vk::PhysicalDeviceVulkan13Features>();
            if (!features.dynamicRendering || !features.synchronization2)
                continue;
            const auto extensions = adapter.enumerateDeviceExtensionProperties();
            if (std::none_of(extensions.begin(), extensions.end(), [](const auto& ext) {
                return std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
            }))
                continue;
            const auto formats = adapter.getSurfaceFormatsKHR(*m_Surface);
            const auto format = std::find_if(formats.begin(), formats.end(), [](const auto& f) {
                return f.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear &&
                    (f.format == vk::Format::eB8G8R8A8Unorm || f.format == vk::Format::eR8G8B8A8Unorm);
            });
            if (format == formats.end())
                continue;

            const auto families = adapter.getQueueFamilyProperties();
            for (uint32_t i = 0; i < families.size(); ++i)
            {
                if ((families[i].queueFlags & vk::QueueFlagBits::eGraphics) && adapter.getSurfaceSupportKHR(i, *m_Surface))
                {
                    m_Family = i;
                    m_Adapter = adapter;
                    m_MaxTextureDimension = properties.limits.maxImageDimension2D;
                    m_Format = *format;
                    if (properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu)
                        return;
                    break;
                }
            }
        }
        if (!*m_Adapter)
            throw std::runtime_error("Vulkan requires a 1.3 graphics/present queue, dynamic rendering, synchronization2 and an SDR swapchain.");
    }

    void VulkanRHI::Initialize(const ViewportDesc& desc)
    {
        if (!desc.Window || !desc.Width || !desc.Height || *m_Instance)
            throw std::invalid_argument("Invalid Vulkan viewport.");

        const vk::ApplicationInfo app("GlareEngine", 1, "GlareEngine", 1, VK_API_VERSION_1_3);
        const char* extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
        vk::InstanceCreateInfo info({}, &app);
        info.setPEnabledExtensionNames(extensions);
        m_Instance = m_Context.createInstance(info);
        m_Surface = m_Instance.createWin32SurfaceKHR({ {}, GetModuleHandleW(nullptr), static_cast<HWND>(desc.Window) });
        SelectAdapter();

        constexpr float priority = 1.0f;
        const vk::DeviceQueueCreateInfo queueInfo({}, m_Family, 1, &priority);
        const char* swapchainExtension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        vk::PhysicalDeviceVulkan13Features features;
        features.setDynamicRendering(true).setSynchronization2(true);
        vk::DeviceCreateInfo deviceInfo;
        deviceInfo.setQueueCreateInfos(queueInfo).setPEnabledExtensionNames(swapchainExtension).setPNext(&features);
        m_Device = m_Adapter.createDevice(deviceInfo);
        m_Queue = m_Device.getQueue(m_Family, 0);
        m_Pool = m_Device.createCommandPool({ vk::CommandPoolCreateFlagBits::eResetCommandBuffer, m_Family });

        if (!desc.VSync)
        {
            const auto modes = m_Adapter.getSurfacePresentModesKHR(*m_Surface);
            for (auto mode : { vk::PresentModeKHR::eMailbox, vk::PresentModeKHR::eImmediate })
            {
                if (std::find(modes.begin(), modes.end(), mode) != modes.end())
                {
                    m_Mode = mode;
                    break;
                }
            }
        }
        CreateLayout();
        for (Frame& frame : m_Frames)
        {
            auto commands = m_Device.allocateCommandBuffers({ *m_Pool, vk::CommandBufferLevel::ePrimary, 1 });
            frame.Commands = std::move(commands.front());
            frame.Completed = m_Device.createFence({ vk::FenceCreateFlagBits::eSignaled });
            frame.Acquired = m_Device.createSemaphore({});
        }
        Resize(desc.Width, desc.Height);
    }

    void VulkanRHI::CreateLayout()
    {
        const vk::DescriptorSetLayoutBinding bindings[] = {
            { 0, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment },
            { 1, vk::DescriptorType::eSampler, 1, vk::ShaderStageFlagBits::eFragment }
        };
        m_SetLayout = m_Device.createDescriptorSetLayout({ {}, bindings });
        const vk::PushConstantRange constants(vk::ShaderStageFlagBits::eVertex, 0, VertexConstantBytes);
        m_PipelineLayout = m_Device.createPipelineLayout({ {}, *m_SetLayout, constants });
        constexpr uint32_t maxTextures = 1024;
        const vk::DescriptorPoolSize sizes[] = {
            { vk::DescriptorType::eSampledImage, maxTextures },
            { vk::DescriptorType::eSampler, maxTextures }
        };
        m_Descriptors = m_Device.createDescriptorPool({ vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, maxTextures, sizes });
        m_Sampler = m_Device.createSampler({ {}, vk::Filter::eLinear, vk::Filter::eLinear });
    }

    vk::ImageSubresourceRange Range(Aspect aspect)
    {
        return { aspect, 0, 1, 0, 1 };
    }

    void VulkanRHI::Resize(uint32_t width, uint32_t height)
    {
        const auto caps = m_Adapter.getSurfaceCapabilitiesKHR(*m_Surface);
        auto extent = caps.currentExtent;
        if (extent.width == UINT32_MAX)
        {
            extent.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (!width || !height || !extent.width || !extent.height)
        {
            m_Extent = vk::Extent2D{};
            return;
        }
        if (!m_Recreate && extent == m_Extent)
            return;

        WaitIdle();
        m_Images.clear();
        uint32_t count = std::max(3u, caps.minImageCount);
        if (caps.maxImageCount)
            count = std::min(count, caps.maxImageCount);
        vk::SwapchainCreateInfoKHR info({}, *m_Surface, count, m_Format.format, m_Format.colorSpace, extent,
            1, vk::ImageUsageFlagBits::eColorAttachment);
        info.setPreTransform(caps.currentTransform).setPresentMode(m_Mode).setClipped(true).setOldSwapchain(*m_Swapchain);
        m_Swapchain = m_Device.createSwapchainKHR(info);
        for (auto image : m_Swapchain.getImages())
        {
            auto view = m_Device.createImageView({ {}, image, vk::ImageViewType::e2D, m_Format.format, {}, Range(Aspect::eColor) });
            m_Images.push_back({ image, std::move(view), m_Device.createSemaphore({}) });
        }
        for (Frame& frame : m_Frames)
        {
            auto depth = CreateImage(extent, DepthFormat, vk::ImageUsageFlagBits::eDepthStencilAttachment, Aspect::eDepth);
            std::swap(frame.Depth, depth);
        }
        m_Extent = extent;
        m_Recreate = false;
    }

    raii::DeviceMemory VulkanRHI::Allocate(vk::MemoryRequirements requirements, vk::MemoryPropertyFlags properties)
    {
        const auto memory = m_Adapter.getMemoryProperties();
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        {
            if ((requirements.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & properties) == properties)
                return m_Device.allocateMemory({ requirements.size, i });
        }
        throw std::runtime_error("No compatible Vulkan memory type.");
    }

    Image VulkanRHI::CreateImage(vk::Extent2D extent, vk::Format format, vk::ImageUsageFlags usage, Aspect aspect)
    {
        Image image;
        image.Handle = m_Device.createImage({ {}, vk::ImageType::e2D, format, { extent.width, extent.height, 1 },
            1, 1, vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal, usage });
        image.Memory = Allocate(image.Handle.getMemoryRequirements(), vk::MemoryPropertyFlagBits::eDeviceLocal);
        image.Handle.bindMemory(*image.Memory, 0);
        image.View = m_Device.createImageView({ {}, *image.Handle, vk::ImageViewType::e2D, format, {}, Range(aspect) });
        return image;
    }

    std::unique_ptr<VulkanBuffer> VulkanRHI::UploadBuffer(vk::BufferUsageFlags flags, std::span<const uint8_t> data)
    {
        auto buffer = std::make_unique<VulkanBuffer>();
        buffer->Handle = m_Device.createBuffer({ {}, data.size(), flags });
        buffer->Memory = Allocate(buffer->Handle.getMemoryRequirements(),
            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        buffer->Handle.bindMemory(*buffer->Memory, 0);
        std::memcpy(buffer->Memory.mapMemory(0, data.size()), data.data(), data.size());
        buffer->Memory.unmapMemory();
        return buffer;
    }

    std::unique_ptr<Buffer> VulkanRHI::CreateBuffer(BufferUsage usage, std::span<const uint8_t> data)
    {
        const size_t stride = usage == BufferUsage::Vertex ? sizeof(Vertex) : sizeof(uint32_t);
        if (data.empty() || data.size() > UINT32_MAX || data.size() % stride)
            throw std::invalid_argument("Invalid Vulkan buffer size.");
        return UploadBuffer(usage == BufferUsage::Vertex ? vk::BufferUsageFlagBits::eVertexBuffer :
            vk::BufferUsageFlagBits::eIndexBuffer, data);
    }

    vk::ImageMemoryBarrier2 Transition(vk::Image image, Aspect aspect, Layout before, Layout after,
        Stage source, Access writes, vk::PipelineStageFlags2 destination, Access reads)
    {
        return { source, writes, destination, reads, before, after,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, Range(aspect) };
    }

    std::unique_ptr<Texture> VulkanRHI::CreateTexture(uint32_t width, uint32_t height, std::span<const uint8_t> rgba)
    {
        if (!width || !height || width > m_MaxTextureDimension || height > m_MaxTextureDimension ||
            rgba.size() != uint64_t(width) * height * 4)
            throw std::invalid_argument("Invalid RGBA8 texture dimensions.");

        auto texture = std::make_unique<VulkanTexture>();
        auto& image = texture->Resource;
        image = CreateImage({ width, height }, vk::Format::eR8G8B8A8Srgb,
            vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled, Aspect::eColor);
        auto staging = UploadBuffer(vk::BufferUsageFlagBits::eTransferSrc, rgba);

        auto commands = m_Device.allocateCommandBuffers({ *m_Pool, vk::CommandBufferLevel::ePrimary, 1 });
        auto& cmd = commands.front();
        cmd.begin({ vk::CommandBufferUsageFlagBits::eOneTimeSubmit });
        const auto upload = Transition(*image.Handle, Aspect::eColor, Layout::eUndefined, Layout::eTransferDstOptimal,
            Stage::eNone, Access::eNone, Stage::eCopy, Access::eTransferWrite);
        cmd.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(upload));
        const vk::BufferImageCopy copy(0, 0, 0, { Aspect::eColor, 0, 0, 1 }, {}, { width, height, 1 });
        cmd.copyBufferToImage(*staging->Handle, *image.Handle, Layout::eTransferDstOptimal, copy);
        const auto sample = Transition(*image.Handle, Aspect::eColor, Layout::eTransferDstOptimal, Layout::eShaderReadOnlyOptimal,
            Stage::eCopy, Access::eTransferWrite, Stage::eFragmentShader, Access::eShaderSampledRead);
        cmd.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(sample));
        cmd.end();
        const vk::CommandBufferSubmitInfo batch(*cmd);
        m_Queue.submit2(vk::SubmitInfo2().setCommandBufferInfos(batch));
        m_Queue.waitIdle();

        auto sets = m_Device.allocateDescriptorSets({ *m_Descriptors, *m_SetLayout });
        texture->Set = std::move(sets.front());
        const vk::DescriptorImageInfo srv({}, *image.View, Layout::eShaderReadOnlyOptimal);
        const vk::DescriptorImageInfo sampler(*m_Sampler);
        const vk::WriteDescriptorSet writes[] = {
            { *texture->Set, 0, 0, 1, vk::DescriptorType::eSampledImage, &srv },
            { *texture->Set, 1, 0, 1, vk::DescriptorType::eSampler, &sampler }
        };
        m_Device.updateDescriptorSets(writes, {});
        return texture;
    }

    raii::ShaderModule VulkanRHI::CreateShader(std::span<const uint8_t> bytes)
    {
        if (bytes.empty() || bytes.size() % sizeof(uint32_t))
            throw std::invalid_argument("Invalid SPIR-V shader size.");

        std::vector<uint32_t> words(bytes.size() / sizeof(uint32_t));
        std::memcpy(words.data(), bytes.data(), bytes.size());
        return m_Device.createShaderModule({ {}, bytes.size(), words.data() });
    }

    std::unique_ptr<GraphicsPipeline> VulkanRHI::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc)
    {
        const auto vs = CreateShader(desc.VS.SPIRV);
        const auto ps = CreateShader(desc.PS.SPIRV);
        const vk::PipelineShaderStageCreateInfo stages[] = {
            { {}, vk::ShaderStageFlagBits::eVertex, *vs, "main" },
            { {}, vk::ShaderStageFlagBits::eFragment, *ps, "main" }
        };

        const vk::VertexInputBindingDescription binding(0, sizeof(Vertex), vk::VertexInputRate::eVertex);
        const vk::VertexInputAttributeDescription attributes[] = {
            { 0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, Position) },
            { 1, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, Normal) },
            { 2, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, UV) }
        };
        const vk::PipelineVertexInputStateCreateInfo input({}, binding, attributes);
        const vk::PipelineInputAssemblyStateCreateInfo assembly({}, vk::PrimitiveTopology::eTriangleList);
        const vk::PipelineViewportStateCreateInfo viewport({}, 1, nullptr, 1, nullptr);
        vk::PipelineRasterizationStateCreateInfo raster;
        raster.setLineWidth(1.0f).setCullMode(vk::CullModeFlagBits::eNone);
        const vk::PipelineMultisampleStateCreateInfo samples;
        const vk::PipelineDepthStencilStateCreateInfo depth({}, true, true, vk::CompareOp::eLessOrEqual);
        vk::PipelineColorBlendAttachmentState color;
        color.setColorWriteMask(vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
            vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA);
        const vk::PipelineColorBlendStateCreateInfo blend({}, false, vk::LogicOp::eCopy, color);
        const vk::DynamicState dynamicStates[] = { vk::DynamicState::eViewport, vk::DynamicState::eScissor };
        const vk::PipelineDynamicStateCreateInfo dynamic({}, dynamicStates);

        const vk::PipelineRenderingCreateInfo rendering(0, m_Format.format, DepthFormat);
        vk::GraphicsPipelineCreateInfo info;
        info.setPNext(&rendering).setStages(stages).setPVertexInputState(&input).setPInputAssemblyState(&assembly)
            .setPViewportState(&viewport).setPRasterizationState(&raster).setPMultisampleState(&samples)
            .setPDepthStencilState(&depth).setPColorBlendState(&blend).setPDynamicState(&dynamic).setLayout(*m_PipelineLayout);
        auto pipeline = std::make_unique<VulkanPipeline>();
        pipeline->Handle = m_Device.createGraphicsPipeline(nullptr, info);
        return pipeline;
    }

    CommandContext* VulkanRHI::BeginFrame(const float clearColor[4])
    {
        if (m_Recreate)
            Resize(m_Extent.width, m_Extent.height);
        if (!m_Extent.width || !m_Extent.height)
            return nullptr;

        auto& frame = m_Frames[m_FrameIndex];
        if (m_Device.waitForFences(*frame.Completed, true, UINT64_MAX) != vk::Result::eSuccess)
            return nullptr;
        try
        {
            const auto [status, index] = m_Swapchain.acquireNextImage(UINT64_MAX, *frame.Acquired);
            if (status != vk::Result::eSuccess && status != vk::Result::eSuboptimalKHR)
                return nullptr;
            m_Recreate = status == vk::Result::eSuboptimalKHR;
            m_ImageIndex = index;
        }
        catch (const vk::OutOfDateKHRError&)
        {
            m_Recreate = true;
            return nullptr;
        }

        auto& cmd = frame.Commands;
        auto& target = m_Images[m_ImageIndex];
        cmd.begin({ vk::CommandBufferUsageFlagBits::eOneTimeSubmit });
        const vk::ImageMemoryBarrier2 barriers[] = {
            Transition(target.Handle, Aspect::eColor, Layout::eUndefined, Layout::eColorAttachmentOptimal,
                Stage::eColorAttachmentOutput, Access::eNone, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite),
            Transition(*frame.Depth.Handle, Aspect::eDepth, Layout::eUndefined, Layout::eDepthStencilAttachmentOptimal,
                Stage::eNone, Access::eNone, Stage::eEarlyFragmentTests | Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite)
        };
        cmd.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barriers));

        const vk::Rect2D area({}, m_Extent);
        vk::RenderingAttachmentInfo color, depth;
        color.setImageView(*target.View).setImageLayout(Layout::eColorAttachmentOptimal)
            .setLoadOp(vk::AttachmentLoadOp::eClear).setStoreOp(vk::AttachmentStoreOp::eStore)
            .setClearValue(vk::ClearColorValue(clearColor[0], clearColor[1], clearColor[2], clearColor[3]));
        depth.setImageView(*frame.Depth.View).setImageLayout(Layout::eDepthStencilAttachmentOptimal)
            .setLoadOp(vk::AttachmentLoadOp::eClear).setStoreOp(vk::AttachmentStoreOp::eDontCare)
            .setClearValue(vk::ClearDepthStencilValue(1.0f, 0));
        cmd.beginRendering(vk::RenderingInfo({}, area, 1, 0, color, &depth));
        const float height = static_cast<float>(m_Extent.height);
        cmd.setViewport(0, vk::Viewport(0, height, static_cast<float>(m_Extent.width), -height, 0, 1));
        cmd.setScissor(0, area);
        return this;
    }

    void VulkanRHI::SetPipeline(GraphicsPipeline& pipeline)
    {
        m_Frames[m_FrameIndex].Commands.bindPipeline(vk::PipelineBindPoint::eGraphics,
            *static_cast<VulkanPipeline&>(pipeline).Handle);
    }

    void VulkanRHI::SetVertexBuffer(Buffer& vertices)
    {
        m_Frames[m_FrameIndex].Commands.bindVertexBuffers(0, *static_cast<VulkanBuffer&>(vertices).Handle, vk::DeviceSize{ 0 });
    }

    void VulkanRHI::SetIndexBuffer(Buffer& indices)
    {
        m_Frames[m_FrameIndex].Commands.bindIndexBuffer(*static_cast<VulkanBuffer&>(indices).Handle, 0, vk::IndexType::eUint32);
    }

    void VulkanRHI::SetTexture(Texture& texture)
    {
        m_Frames[m_FrameIndex].Commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_PipelineLayout,
            0, *static_cast<VulkanTexture&>(texture).Set, {});
    }

    void VulkanRHI::SetConstants(std::span<const float> values)
    {
        if (values.size_bytes() != VertexConstantBytes)
            throw std::invalid_argument("Expected 16 vertex constants.");
        m_Frames[m_FrameIndex].Commands.pushConstants<float>(*m_PipelineLayout, vk::ShaderStageFlagBits::eVertex, 0, values);
    }

    void VulkanRHI::DrawIndexed(uint32_t count, uint32_t firstIndex)
    {
        m_Frames[m_FrameIndex].Commands.drawIndexed(count, 1, firstIndex, 0, 0);
    }

    void VulkanRHI::Present()
    {
        auto& frame = m_Frames[m_FrameIndex];
        auto& cmd = frame.Commands;
        auto& target = m_Images[m_ImageIndex];
        cmd.endRendering();
        const auto barrier = Transition(target.Handle, Aspect::eColor, Layout::eColorAttachmentOptimal, Layout::ePresentSrcKHR,
            Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eNone, Access::eNone);
        cmd.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
        cmd.end();

        const vk::SemaphoreSubmitInfo acquired(*frame.Acquired, 0, Stage::eColorAttachmentOutput);
        const vk::CommandBufferSubmitInfo commands(*cmd);
        const vk::SemaphoreSubmitInfo rendered(*target.Rendered, 0, Stage::eAllCommands);
        m_Device.resetFences(*frame.Completed);
        m_Queue.submit2(vk::SubmitInfo2({}, acquired, commands, rendered), *frame.Completed);
        try
        {
            const auto status = m_Queue.presentKHR({ *target.Rendered, *m_Swapchain, m_ImageIndex });
            m_Recreate |= status == vk::Result::eSuboptimalKHR;
        }
        catch (const vk::OutOfDateKHRError&)
        {
            m_Recreate = true;
        }
        m_FrameIndex = (m_FrameIndex + 1) % m_Frames.size();
    }
}

    std::unique_ptr<DynamicRHI> CreateVulkanRHI()
    {
        return std::make_unique<VulkanRHI>();
    }
}

