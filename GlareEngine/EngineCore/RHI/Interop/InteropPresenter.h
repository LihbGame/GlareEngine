#pragma once

#include <Windows.h>
#include <d3d12.h>
#include <cstdint>
#include <memory>

namespace GlareEngine::RHI
{
    // D3D12 renders into three shared textures. Vulkan owns the window surface.
    class InteropPresenter
    {
    public:
        InteropPresenter();
        ~InteropPresenter();
        void Initialize(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
            uint32_t width, uint32_t height);
        void Resize(uint32_t width, uint32_t height);
        // Borrowed until Resize or destruction. The caller must return it to COMMON before Present.
        ID3D12Resource* GetBuffer(uint32_t index);
        void Present(uint32_t index, bool vsync);

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
    };
}
