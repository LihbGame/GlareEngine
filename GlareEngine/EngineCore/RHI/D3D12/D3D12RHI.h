#pragma once

#include "RHI/DynamicRHI.h"

struct IDXGISwapChain4;
namespace GlareEngine
{
    class ColorBuffer;

    namespace RHI
    {
        // Native access is confined to passes that still use GraphicsContext and FSR.
        class D3D12RHI : public DynamicRHI
        {
        public:
            virtual ColorBuffer& BackBuffer() = 0;
            virtual IDXGISwapChain4* SwapChain() const = 0;
        };

        std::unique_ptr<D3D12RHI> CreateD3D12RHI(bool requireDXR, bool vulkanPresent);
    }
}
