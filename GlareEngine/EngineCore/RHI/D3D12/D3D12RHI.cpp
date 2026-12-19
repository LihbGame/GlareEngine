#include "D3D12RHI.h"
#include "Graphics/GraphicsCore.h"
#include "Graphics/DepthBuffer.h"
#include "Graphics/CommandContext.h"
#include "Graphics/CommandListManager.h"
#include "Graphics/GraphicsCommon.h"
#include "Graphics/RootSignature.h"
#include "Graphics/SamplerManager.h"
#include "Graphics/FSR.h"
#if GLARE_HAS_VULKAN
#include "RHI/Interop/InteropPresenter.h"
#endif
#include <stdexcept>

namespace GlareEngine::RHI
{
    namespace
    {
        constexpr uint32_t BufferCount = 3;
        constexpr auto DepthFormat = DXGI_FORMAT_D32_FLOAT;

        struct D3D12Buffer final : Buffer, GPUBuffer
        {
            D3D12Buffer() { m_ResourceFlags = D3D12_RESOURCE_FLAG_NONE; }
            void CreateDerivedViews() override {} // IA buffers need no descriptors.
        };

        struct D3D12Texture final : Texture
        {
            ColorBuffer Image;
        };

        struct D3D12Pipeline final : GraphicsPipeline
        {
            RootSignature Signature;
            GraphicsPSO State;
        };

        class Device final : public D3D12RHI, private CommandContext
        {
        public:
            Device(bool requireDXR, bool vulkanPresent)
                : m_RequireDXR(requireDXR), m_VulkanPresent(vulkanPresent) {}

            ~Device() override
            {
                if (!m_Initialized)
                    return;
                WaitIdle();
                if (m_Chain)
                    m_Chain->SetFullscreenState(FALSE, nullptr);
                for (auto& buffer : m_Buffers)
                    buffer.Destroy();
                m_Depth.Destroy();
                m_Chain.Reset();
#if GLARE_HAS_VULKAN
                m_Interop.reset();
#endif
                ShutdownGraphics();
            }

            void Initialize(const ViewportDesc& desc) override
            {
                if (!desc.Window || !desc.Width || !desc.Height || m_Initialized || g_Device)
                    throw std::invalid_argument("Invalid D3D12 viewport");
                // The legacy descriptor heaps and context pools are process-wide.
                static bool started = false;
                if (started)
                    throw std::logic_error("D3D12 device recreation requires restarting the application.");
                started = true;
                InitializeGraphics(m_RequireDXR);
                m_Initialized = true;
                m_Desc = desc;
                HWND window = static_cast<HWND>(desc.Window);
                if (m_VulkanPresent)
                {
#if GLARE_HAS_VULKAN
                    if (FSR::GetInstance()->FrameInterpolationEnabled())
                        throw std::runtime_error("Frame generation requires a DXGI swap chain.");
                    const std::unique_ptr<HINSTANCE__, decltype(&FreeLibrary)> loader(
                        LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), FreeLibrary);
                    if (!loader)
                        throw std::runtime_error("Vulkan loader not found.");
                    m_Interop = std::make_unique<InteropPresenter>();
                    m_Interop->Initialize(window, g_Device, g_CommandManager.GetCommandQueue(), desc.Width, desc.Height);
#else
                    throw std::runtime_error("Vulkan presentation was disabled at build time.");
#endif
                }
                else
                    CreateSwapChain(window);
                AcquireBuffers();
            }

            ColorBuffer& BackBuffer() override { return m_Buffers[m_Index]; }
            IDXGISwapChain4* SwapChain() const override { return m_Chain.Get(); }
            void WaitIdle() override { g_CommandManager.IdleGPU(); }

            void Resize(uint32_t width, uint32_t height) override
            {
                m_Suspended = !width || !height;
                if (m_Suspended || (width == m_Desc.Width && height == m_Desc.Height))
                    return;
                WaitIdle();
                for (auto& buffer : m_Buffers)
                    buffer.Destroy();
                m_Desc.Width = width;
                m_Desc.Height = height;
#if GLARE_HAS_VULKAN
                if (m_Interop)
                    m_Interop->Resize(width, height);
                else
#endif
                    ThrowIfFailed(m_Chain->ResizeBuffers(BufferCount, width, height, Display::g_SwapChainFormat, 0));
                AcquireBuffers();
            }

            std::unique_ptr<Buffer> CreateBuffer(BufferUsage usage, std::span<const uint8_t> data) override
            {
                const uint32_t stride = usage == BufferUsage::Vertex ? sizeof(Vertex) : sizeof(uint32_t);
                if (data.empty() || data.size() > UINT32_MAX || data.size() % stride)
                    throw std::invalid_argument("Invalid D3D12 buffer size");
                auto buffer = std::make_unique<D3D12Buffer>();
                buffer->Create(L"RHI geometry", static_cast<uint32_t>(data.size() / stride), stride, data.data());
                return buffer;
            }

            std::unique_ptr<Texture> CreateTexture(uint32_t width, uint32_t height, std::span<const uint8_t> rgba) override
            {
                if (!width || !height || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
                    height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || rgba.size() != size_t(width) * height * 4)
                    throw std::invalid_argument("Invalid D3D12 RGBA texture");
                auto texture = std::make_unique<D3D12Texture>();
                texture->Image.Create2D(L"RHI base color", width * 4, width, height, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, rgba.data());
                return texture;
            }

            std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) override
            {
                auto pipeline = std::make_unique<D3D12Pipeline>();
                auto& signature = pipeline->Signature;
                signature.Reset(2, 1);
                signature[0].InitAsConstants(0, 16, D3D12_SHADER_VISIBILITY_VERTEX);
                signature[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1, D3D12_SHADER_VISIBILITY_PIXEL);
                signature.InitStaticSampler(0, SamplerLinearWrapDesc, D3D12_SHADER_VISIBILITY_PIXEL);
                signature.Finalize(L"RHI graphics", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
                const D3D12_INPUT_ELEMENT_DESC layout[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, Position) },
                    { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, Normal) },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, UV) }
                };
                auto& state = pipeline->State;
                state.SetRootSignature(signature);
                state.SetRasterizerState(RasterizerTwoSided);
                state.SetDepthStencilState(DepthStateReadWrite);
                state.SetBlendState(BlendDisable);
                state.SetSampleMask(UINT32_MAX);
                state.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
                state.SetInputLayout(_countof(layout), layout);
                state.SetRenderTargetFormat(Display::g_SwapChainFormat, DepthFormat);
                state.SetVertexShader(desc.VS.DXIL.data(), desc.VS.DXIL.size());
                state.SetPixelShader(desc.PS.DXIL.data(), desc.PS.DXIL.size());
                state.Finalize();
                return pipeline;
            }

            CommandContext* BeginFrame(const float clearColor[4]) override
            {
                if (m_Suspended)
                    return nullptr;
                m_Depth.Create(L"RHI depth", m_Desc.Width, m_Desc.Height, DepthFormat);
                m_Context = &GraphicsContext::Begin();
                m_Context->TransitionResource(BackBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET);
                m_Context->TransitionResource(m_Depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
                BackBuffer().SetClearColor(Color(clearColor[0], clearColor[1], clearColor[2], clearColor[3]));
                m_Context->ClearColor(BackBuffer());
                m_Context->ClearDepth(m_Depth);
                m_Context->SetRenderTarget(BackBuffer().GetRTV(), m_Depth.GetDSV());
                m_Context->SetViewportAndScissor(0, 0, m_Desc.Width, m_Desc.Height);
                m_Context->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                return this;
            }

            void Present() override
            {
                // Legacy scene passes already submitted their own graphics contexts.
                auto& context = m_Context ? *m_Context : GraphicsContext::Begin(L"Present");
                context.TransitionResource(BackBuffer(), D3D12_RESOURCE_STATE_PRESENT, true);
                context.Finish();
                m_Context = nullptr;
#if GLARE_HAS_VULKAN
                if (m_Interop)
                {
                    m_Interop->Present(m_Index, m_Desc.VSync);
                    m_Index = (m_Index + 1) % BufferCount;
                    return;
                }
#endif
                ThrowIfFailed(m_Chain->Present(m_Desc.VSync ? 1 : 0, 0));
                m_Index = m_Chain->GetCurrentBackBufferIndex();
            }

        private:
            void CreateSwapChain(HWND window)
            {
                ComPtr<IDXGIFactory4> factory;
                ThrowIfFailed(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
                DXGI_SWAP_CHAIN_DESC1 desc{};
                desc.Width = m_Desc.Width;
                desc.Height = m_Desc.Height;
                desc.Format = Display::g_SwapChainFormat;
                desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                desc.BufferCount = BufferCount;
                desc.SampleDesc.Count = 1;
                desc.Scaling = DXGI_SCALING_NONE;
                desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
                desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
                DXGI_SWAP_CHAIN_FULLSCREEN_DESC fullscreen{};
                fullscreen.Windowed = TRUE;

                auto* fsr = FSR::GetInstance();
                if (fsr->FrameInterpolationEnabled())
                {
                    ffx::CreateContextDescFrameGenerationSwapChainForHwndDX12 generation{};
                    generation.hwnd = window;
                    generation.desc = &desc;
                    generation.fullscreenDesc = &fullscreen;
                    generation.gameQueue = g_CommandManager.GetCommandQueue();
                    IDXGISwapChain4* chain = nullptr;
                    generation.swapchain = &chain;
                    generation.dxgiFactory = factory.Detach(); // FSR::CreateSwapChain releases the factory.
                    fsr->CreateSwapChain(generation);
                    if (!chain)
                        throw std::runtime_error("FSR swap chain creation failed.");
                    m_Chain = chain;
                    return;
                }

                ComPtr<IDXGISwapChain1> chain;
                ThrowIfFailed(factory->CreateSwapChainForHwnd(g_CommandManager.GetCommandQueue(), window,
                    &desc, &fullscreen, nullptr, &chain));
                ThrowIfFailed(chain.As(&m_Chain));
            }

            void AcquireBuffers()
            {
                for (uint32_t i = 0; i < BufferCount; ++i)
                {
                    ComPtr<ID3D12Resource> buffer;
#if GLARE_HAS_VULKAN
                    if (m_Interop)
                        buffer = m_Interop->GetBuffer(i);
                    else
#endif
                        ThrowIfFailed(m_Chain->GetBuffer(i, IID_PPV_ARGS(&buffer)));
                    m_Buffers[i].CreateFromSwapChain(L"Primary SwapChain Buffer", buffer.Detach());
                }
                m_Index = m_Chain ? m_Chain->GetCurrentBackBufferIndex() : 0;
            }

            void SetPipeline(GraphicsPipeline& pipeline) override
            {
                auto& native = static_cast<D3D12Pipeline&>(pipeline);
                m_Context->SetRootSignature(native.Signature);
                m_Context->SetPipelineState(native.State);
            }

            void SetVertexBuffer(Buffer& vertices) override
            {
                m_Context->SetVertexBuffer(0, static_cast<D3D12Buffer&>(vertices).VertexBufferView());
            }

            void SetIndexBuffer(Buffer& indices) override
            {
                m_Context->SetIndexBuffer(static_cast<D3D12Buffer&>(indices).IndexBufferView());
            }

            void SetTexture(Texture& texture) override
            {
                auto& image = static_cast<D3D12Texture&>(texture).Image;
                m_Context->TransitionResource(image, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                m_Context->SetDynamicDescriptor(1, 0, image.GetSRV());
            }

            void SetConstants(std::span<const float> values) override
            {
                if (values.size() != 16)
                    throw std::invalid_argument("Expected 16 vertex constants");
                m_Context->SetConstantArray(0, 16, values.data());
            }

            void DrawIndexed(uint32_t count, uint32_t firstIndex) override
            {
                m_Context->DrawIndexed(count, firstIndex);
            }

            bool m_RequireDXR;
            bool m_VulkanPresent;
            bool m_Initialized = false;
            bool m_Suspended = false;
            ViewportDesc m_Desc{};
            ComPtr<IDXGISwapChain4> m_Chain;
#if GLARE_HAS_VULKAN
            std::unique_ptr<InteropPresenter> m_Interop;
#endif
            ColorBuffer m_Buffers[BufferCount];
            DepthBuffer m_Depth;
            uint32_t m_Index = 0;
            GraphicsContext* m_Context = nullptr;
        };
    }

    std::unique_ptr<D3D12RHI> CreateD3D12RHI(bool requireDXR, bool vulkanPresent)
    {
        return std::make_unique<Device>(requireDXR, vulkanPresent);
    }
}
