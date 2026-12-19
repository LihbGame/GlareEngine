#include "D3D12/D3D12RHI.h"
#include <stdexcept>

namespace GlareEngine::RHI
{
#if GLARE_HAS_VULKAN
    std::unique_ptr<DynamicRHI> CreateVulkanRHI();
#endif

    std::unique_ptr<DynamicRHI> Create(Backend backend)
    {
        switch (backend)
        {
        case Backend::D3D12:
            return CreateD3D12RHI(false, false);
        case Backend::Vulkan:
#if GLARE_HAS_VULKAN
            return CreateVulkanRHI();
#else
            throw std::runtime_error("Vulkan was disabled at build time. Configure with GLARE_ENABLE_VULKAN=ON.");
#endif
        }
        throw std::invalid_argument("Unknown graphics backend");
    }
}
