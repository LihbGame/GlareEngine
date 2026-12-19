#include "ModelViewer.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <vector>
#include <assimp/cimport.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <DirectXTex.h>

#include "CompiledShaders/ModelViewerVS.h"
#include "CompiledShaders/ModelViewerPS.h"
#if GLARE_HAS_VULKAN
#include "ModelViewerVS.spv.h"
#include "ModelViewerPS.spv.h"
#endif

namespace GlareEngine
{
    namespace
    {
        constexpr const char* AssetDirectory = "../Resource/Model/SciFiHelmet/glTF";

        template<typename T>
        std::span<const uint8_t> Bytes(const std::vector<T>& data)
        {
            return { reinterpret_cast<const uint8_t*>(data.data()), data.size() * sizeof(T) };
        }

        DirectX::ScratchImage LoadMap(const wchar_t* filename)
        {
            using namespace DirectX;
            ScratchImage image;
            const auto path = std::filesystem::path(AssetDirectory) / filename;
            if (FAILED(LoadFromWICFile(path.c_str(), WIC_FLAGS_FORCE_RGB | WIC_FLAGS_IGNORE_SRGB, nullptr, image))
                || image.GetMetadata().format != DXGI_FORMAT_R8G8B8A8_UNORM)
                throw std::runtime_error("Expected RGBA8 texture at " + path.string());
            return image;
        }

        std::unique_ptr<RHI::Texture> LoadMaterial(RHI::DynamicRHI& device)
        {
            const auto color = LoadMap(L"SciFiHelmet_BaseColor.png");
            const auto normal = LoadMap(L"SciFiHelmet_Normal.png");
            const auto surface = LoadMap(L"SciFiHelmet_MetallicRoughness.png");
            const auto occlusion = LoadMap(L"SciFiHelmet_AmbientOcclusion.png");
            const auto width = static_cast<uint32_t>(color.GetMetadata().width);
            const auto height = static_cast<uint32_t>(color.GetMetadata().height);
            for (const auto* map : { &color, &normal, &surface, &occlusion })
            {
                if (map->GetMetadata().width != width || map->GetMetadata().height != height
                    || map->GetPixelsSize() != size_t(width) * height * 4)
                    throw std::runtime_error("Incompatible SciFiHelmet texture dimensions");
            }

            // One texture binding. The upper half stores RGB + AO, the lower half stores
            // tangent normal XY + metallic + roughness. All UV islands have a padded border.
            const size_t size = color.GetPixelsSize();
            std::vector<uint8_t> pixels(size * 2);
            auto* upper = pixels.data();
            auto* lower = upper + size;
            const auto* ao = occlusion.GetPixels();
            const auto* mr = surface.GetPixels();
            std::copy_n(color.GetPixels(), size, upper);
            std::copy_n(normal.GetPixels(), size, lower);
            for (size_t i = 0; i < size; i += 4)
            {
                upper[i + 3] = ao[i];
                lower[i + 2] = mr[i + 2];
                lower[i + 3] = mr[i + 1];
            }
            return device.CreateTexture(width, height * 2, pixels);
        }
    }

    ModelViewer::ModelViewer(RHI::DynamicRHI& device)
    {
        const auto path = (std::filesystem::path(AssetDirectory) / "SciFiHelmet.gltf").string();
        std::unique_ptr<const aiScene, decltype(&aiReleaseImport)> scene(
            aiImportFile(path.c_str(), aiProcess_Triangulate | aiProcess_FlipUVs | aiProcess_JoinIdenticalVertices),
            aiReleaseImport);
        if (!scene)
            throw std::runtime_error("Cannot load " + path + ": " + aiGetErrorString());
        if (scene->mNumMeshes != 1)
            throw std::runtime_error("Expected one SciFiHelmet mesh");

        const aiMesh& mesh = *scene->mMeshes[0];
        if (!mesh.HasPositions() || !mesh.HasNormals() || !mesh.HasTextureCoords(0) || !mesh.HasFaces())
            throw std::runtime_error("Missing SciFiHelmet mesh attributes");

        auto low = mesh.mVertices[0];
        auto high = low;
        for (unsigned i = 1; i < mesh.mNumVertices; ++i)
        {
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                low[axis] = (std::min)(low[axis], mesh.mVertices[i][axis]);
                high[axis] = (std::max)(high[axis], mesh.mVertices[i][axis]);
            }
        }
        const auto center = (low + high) * 0.5f;
        float radius = 0;
        for (unsigned i = 0; i < mesh.mNumVertices; ++i)
            radius = (std::max)(radius, (mesh.mVertices[i] - center).Length());
        if (radius <= 0)
            throw std::runtime_error("Degenerate SciFiHelmet bounds");

        std::vector<RHI::Vertex> vertices;
        vertices.reserve(mesh.mNumVertices);
        for (unsigned i = 0; i < mesh.mNumVertices; ++i)
        {
            const auto p = (mesh.mVertices[i] - center) / radius;
            const auto n = mesh.mNormals[i];
            const auto uv = mesh.mTextureCoords[0][i];
            vertices.push_back({ { p.x, p.y, p.z }, { n.x, n.y, n.z }, { uv.x, uv.y } });
        }
        std::vector<uint32_t> indices;
        indices.reserve(mesh.mNumFaces * 3);
        for (unsigned i = 0; i < mesh.mNumFaces; ++i)
        {
            const auto& face = mesh.mFaces[i];
            if (face.mNumIndices != 3)
                throw std::runtime_error("Expected triangle faces in SciFiHelmet");
            indices.insert(indices.end(), face.mIndices, face.mIndices + 3);
        }

        m_IndexCount = static_cast<uint32_t>(indices.size());
        m_Vertices = device.CreateBuffer(RHI::BufferUsage::Vertex, Bytes(vertices));
        m_Indices = device.CreateBuffer(RHI::BufferUsage::Index, Bytes(indices));
        m_Material = LoadMaterial(device);
        RHI::GraphicsPipelineDesc pipeline{};
        pipeline.VS.DXIL = g_pModelViewerVS;
        pipeline.PS.DXIL = g_pModelViewerPS;
#if GLARE_HAS_VULKAN
        pipeline.VS.SPIRV = { reinterpret_cast<const uint8_t*>(g_spvModelViewerVS), sizeof(g_spvModelViewerVS) };
        pipeline.PS.SPIRV = { reinterpret_cast<const uint8_t*>(g_spvModelViewerPS), sizeof(g_spvModelViewerPS) };
#endif
        m_Pipeline = device.CreateGraphicsPipeline(pipeline);
    }

    void ModelViewer::Draw(RHI::CommandContext& context, float aspect, float angleRadians)
    {
        // Fit a unit bounding sphere to the narrower dimension with a small margin.
        constexpr float distance = 3.6f;
        const float focal = 0.92f * std::sqrt(distance * distance - 1.0f) * (std::min)(aspect, 1.0f);
        constexpr float nearPlane = 0.1f;
        constexpr float farPlane = 10.0f;
        constexpr float depth = farPlane / (farPlane - nearPlane);
        const float c = std::cos(angleRadians);
        const float s = std::sin(angleRadians);
        const float constants[] =
        {
            c, 0, s, 0,
            0, 1, 0, 0,
            -s, 0, c, -distance,
            focal / aspect, focal, depth, -nearPlane * depth
        };

        context.SetPipeline(*m_Pipeline);
        context.SetVertexBuffer(*m_Vertices);
        context.SetIndexBuffer(*m_Indices);
        context.SetTexture(*m_Material);
        context.SetConstants(constants);
        context.DrawIndexed(m_IndexCount, 0);
    }
}
