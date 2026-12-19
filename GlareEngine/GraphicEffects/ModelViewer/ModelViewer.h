#pragma once

#include "RHI/DynamicRHI.h"

namespace GlareEngine
{
    class ModelViewer
    {
    public:
        explicit ModelViewer(RHI::DynamicRHI& device);
        void Draw(RHI::CommandContext& context, float aspect, float angleRadians);

    private:
        std::unique_ptr<RHI::Buffer> m_Vertices;
        std::unique_ptr<RHI::Buffer> m_Indices;
        std::unique_ptr<RHI::Texture> m_Material;
        std::unique_ptr<RHI::GraphicsPipeline> m_Pipeline;
        uint32_t m_IndexCount = 0;
    };
}
