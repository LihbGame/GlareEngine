#pragma once

#include <cstdint>
#include <memory>
#include <span>

namespace GlareEngine::RHI
{
    enum class Backend { D3D12, Vulkan };
    enum class BufferUsage { Vertex, Index };

    struct ViewportDesc
    {
        void* Window;
        uint32_t Width;
        uint32_t Height;
        bool VSync;
    };

    // Current graphics layout: triangle list, uint32 indices and a single vertex stream.
    struct Vertex
    {
        float Position[3];
        float Normal[3];
        float UV[2];
    };

    struct ShaderCode
    {
        std::span<const uint8_t> DXIL;
        std::span<const uint8_t> SPIRV;
    };

    struct GraphicsPipelineDesc
    {
        ShaderCode VS;
        ShaderCode PS;
    };

    struct Buffer { virtual ~Buffer() = default; };
    struct Texture { virtual ~Texture() = default; };
    struct GraphicsPipeline { virtual ~GraphicsPipeline() = default; };

    // Resources belong to one device and must outlive their submitted commands.
    class CommandContext
    {
    public:
        virtual ~CommandContext() = default;
        virtual void SetPipeline(GraphicsPipeline& pipeline) = 0;
        virtual void SetVertexBuffer(Buffer& vertices) = 0;
        virtual void SetIndexBuffer(Buffer& indices) = 0;
        // One sRGB RGBA8 texture, linear wrap sampling and 16 vertex constants.
        virtual void SetTexture(Texture& texture) = 0;
        virtual void SetConstants(std::span<const float> values) = 0;
        virtual void DrawIndexed(uint32_t count, uint32_t firstIndex) = 0;
    };

    class DynamicRHI
    {
    public:
        virtual ~DynamicRHI() = default;
        // Initialize once on the render thread. Resize to zero suspends rendering.
        virtual void Initialize(const ViewportDesc& desc) = 0;
        virtual void Resize(uint32_t width, uint32_t height) = 0;
        virtual void WaitIdle() = 0;
        virtual std::unique_ptr<Buffer> CreateBuffer(BufferUsage usage, std::span<const uint8_t> data) = 0;
        virtual std::unique_ptr<Texture> CreateTexture(uint32_t width, uint32_t height, std::span<const uint8_t> rgba) = 0;
        virtual std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
        // A null context means the surface is temporarily unavailable.
        virtual CommandContext* BeginFrame(const float clearColor[4]) = 0;
        virtual void Present() = 0;
    };

    std::unique_ptr<DynamicRHI> Create(Backend backend);
}
