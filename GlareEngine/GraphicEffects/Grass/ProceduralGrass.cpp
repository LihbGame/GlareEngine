#include "ProceduralGrass.h"

#include <algorithm>
#include <cmath>
#include <vector>
#include "Engine/EngineGlobal.h"
#include "Engine/EngineProfiling.h"
#include "Engine/Scene.h"
#include "EngineGUI.h"
#include "Graphics/BufferManager.h"
#include "Graphics/GraphicsCommon.h"
#include "Graphics/Render.h"
#include "Graphics/SamplerManager.h"
#include "Shadow/ShadowMap.h"

#include "CompiledShaders/GrassResetArgsCS.h"
#include "CompiledShaders/GrassScatterCS.h"
#include "CompiledShaders/GrassVS.h"
#include "CompiledShaders/GrassShadowVS.h"
#include "CompiledShaders/GrassDeferredPS.h"
#include "CompiledShaders/GrassForwardPS.h"

using namespace DirectX;
using namespace GlareEngine;
using namespace GlareEngine::Render;

namespace
{
    void InitCommonStaticSamplers(RootSignature& rootSig)
    {
        SamplerDesc wrapDesc;
        wrapDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;

        SamplerDesc anisoDesc;

        SamplerDesc shadowDesc;
        shadowDesc.Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        shadowDesc.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        shadowDesc.SetTextureAddressMode(D3D12_TEXTURE_ADDRESS_MODE_BORDER);

        SamplerDesc clampDesc;
        clampDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        clampDesc.SetTextureAddressMode(D3D12_TEXTURE_ADDRESS_MODE_CLAMP);

        SamplerDesc volumeDesc;
        volumeDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;

        SamplerDesc pointClampDesc;
        pointClampDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        pointClampDesc.SetTextureAddressMode(D3D12_TEXTURE_ADDRESS_MODE_CLAMP);

        SamplerDesc pointBorderDesc;
        pointBorderDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        pointBorderDesc.SetTextureAddressMode(D3D12_TEXTURE_ADDRESS_MODE_BORDER);

        SamplerDesc linearBorderDesc;
        linearBorderDesc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        linearBorderDesc.SetTextureAddressMode(D3D12_TEXTURE_ADDRESS_MODE_BORDER);

        rootSig.InitStaticSampler(10, wrapDesc);
        rootSig.InitStaticSampler(11, anisoDesc);
        rootSig.InitStaticSampler(12, shadowDesc);
        rootSig.InitStaticSampler(13, clampDesc);
        rootSig.InitStaticSampler(14, volumeDesc);
        rootSig.InitStaticSampler(15, pointClampDesc);
        rootSig.InitStaticSampler(16, pointBorderDesc);
        rootSig.InitStaticSampler(17, linearBorderDesc);
    }

    std::vector<uint16_t> BuildBladeIndices(uint32_t segments)
    {
        std::vector<uint16_t> indices;
        indices.reserve((segments * 2 - 1) * 3 + 1);
        for (uint32_t r = 0; r + 1 < segments; ++r)
        {
            const uint16_t v0 = static_cast<uint16_t>(r * 2);
            const uint16_t v1 = static_cast<uint16_t>(r * 2 + 1);
            const uint16_t v2 = static_cast<uint16_t>((r + 1) * 2);
            const uint16_t v3 = static_cast<uint16_t>((r + 1) * 2 + 1);

            indices.push_back(v0);
            indices.push_back(v1);
            indices.push_back(v2);

            indices.push_back(v1);
            indices.push_back(v3);
            indices.push_back(v2);
        }

        // Sharp blade tip triangle
        const uint16_t lastL = static_cast<uint16_t>((segments - 1) * 2);
        const uint16_t lastR = static_cast<uint16_t>((segments - 1) * 2 + 1);
        const uint16_t tip   = static_cast<uint16_t>(segments * 2);
        indices.push_back(lastL);
        indices.push_back(lastR);
        indices.push_back(tip);

        // Pad to 4-byte boundary for ByteAddressBuffer creation
        if ((indices.size() & 1u) != 0u)
        {
            indices.push_back(0);
        }
        return indices;
    }
}

ProceduralGrass::ProceduralGrass(ProceduralTerrain* terrain)
    : mTerrain(terrain)
{
    mObjectType = ObjectType::Grass;
    SetName(L"Procedural Grass");
    SetShadowFlag(true);
    SetShadowRenderFlag(true);
    Initialize();
}

ProceduralGrass::~ProceduralGrass()
{
    mIndirectArgs.Destroy();
    for (uint32_t lod = 0; lod < kLODCount; ++lod)
    {
        mBladeBuffers[lod].Destroy();
        mLODIndexBuffers[lod].Destroy();
    }
}

void ProceduralGrass::Initialize()
{
    if (mInitialized)
    {
        return;
    }

    BuildRootSignatures();
    BuildPipelineStates();
    BuildIndexBuffers();

    // 3 x D3D12_DRAW_INDEXED_ARGUMENTS (60 bytes), rounded to 64 bytes (16 uint32s)
    mIndirectArgs.Create(L"Grass Indirect Args", 16, sizeof(uint32_t));
    mBladeBuffers[0].Create(L"Grass Blades LOD0", kMaxInstancesLOD[0], kBladeInstanceBytes);
    mBladeBuffers[1].Create(L"Grass Blades LOD1", kMaxInstancesLOD[1], kBladeInstanceBytes);
    mBladeBuffers[2].Create(L"Grass Blades LOD2", kMaxInstancesLOD[2], kBladeInstanceBytes);

    mDrawIndexedIndirectSig.Reset(1);
    mDrawIndexedIndirectSig[0].DrawIndexed();
    mDrawIndexedIndirectSig.Finalize();

    mInitialized = true;
}

void ProceduralGrass::BuildRootSignatures()
{
    // Compute root signature (ResetArgs + Scatter)
    mScatterRootSig.Reset(7, 8);
    mScatterRootSig[0].InitAsConstantBuffer(0); // b0: MainPass
    mScatterRootSig[1].InitAsConstantBuffer(1); // b1: GrassCB
    mScatterRootSig[2].InitAsBufferUAV(0);      // u0: gIndirectArgs
    mScatterRootSig[3].InitAsBufferUAV(1);      // u1: gBladesLOD0
    mScatterRootSig[4].InitAsBufferUAV(2);      // u2: gBladesLOD1
    mScatterRootSig[5].InitAsBufferUAV(3);      // u3: gBladesLOD2
    mScatterRootSig[6].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 62, MAX2DSRVSIZE); // t62: gSRVMap[]
    InitCommonStaticSamplers(mScatterRootSig);
    mScatterRootSig.Finalize(L"ProceduralGrass Scatter RS");

    // Graphics root signature (DepthOnly + Deferred + Forward + Shadow)
    mDrawRootSig.Reset(6, 8);
    mDrawRootSig[0].InitAsConstantBuffer(0);    // b0: MainPass
    mDrawRootSig[1].InitAsConstantBuffer(1);    // b1: GrassCB
    mDrawRootSig[2].InitAsConstants(2, 4);      // b2: GrassDrawPassCB (4 uint32s)
    mDrawRootSig[3].InitAsBufferSRV(0, 2);      // t0, space2: gBladeInstances
    mDrawRootSig[4].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 30, MAXCUBESRVSIZE); // t30: gCubeMaps[]
    mDrawRootSig[5].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 62, MAX2DSRVSIZE);   // t62: gSRVMap[]
    InitCommonStaticSamplers(mDrawRootSig);
    mDrawRootSig.Finalize(L"ProceduralGrass Draw RS");
}

void ProceduralGrass::BuildPipelineStates()
{
    // Compute PSOs
    mResetArgsPSO.SetRootSignature(mScatterRootSig);
    mResetArgsPSO.SetComputeShader(g_pGrassResetArgsCS, sizeof(g_pGrassResetArgsCS));
    mResetArgsPSO.Finalize();

    mScatterPSO.SetRootSignature(mScatterRootSig);
    mScatterPSO.SetComputeShader(g_pGrassScatterCS, sizeof(g_pGrassScatterCS));
    mScatterPSO.Finalize();

    D3D12_RASTERIZER_DESC wireframeRaster = RasterizerTwoSided;
    wireframeRaster.FillMode = D3D12_FILL_MODE_WIREFRAME;

    D3D12_RASTERIZER_DESC grassShadowRaster = RasterizerShadowTwoSided;
    grassShadowRaster.DepthBias = 600;
    grassShadowRaster.SlopeScaledDepthBias = 1.25f;
    grassShadowRaster.DepthBiasClamp = 0.0f;

    // Deferred GBuffer PSO (6 render targets, pure vertex pulling -> 0 input layout)
    mDeferredPSO.SetRootSignature(mDrawRootSig);
    mDeferredPSO.SetVertexShader(g_pGrassVS, sizeof(g_pGrassVS));
    mDeferredPSO.SetPixelShader(g_pGrassDeferredPS, sizeof(g_pGrassDeferredPS));
    mDeferredPSO.SetInputLayout(0, nullptr);
    mDeferredPSO.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
    mDeferredPSO.SetSampleMask(0xFFFFFFFF);
    mDeferredPSO.SetRenderTargetFormats(Render::GBUFFER_Count, Render::GBufferFormat, g_SceneDepthBuffer.GetFormat());
    mDeferredPSO.SetDepthStencilState(DepthStateReadWriteReversed);
    mDeferredPSO.SetBlendState(BlendDisable);
    mDeferredPSO.SetRasterizerState(RasterizerTwoSided);
    mDeferredPSO.Finalize();

    mDeferredWireframePSO = mDeferredPSO;
    mDeferredWireframePSO.SetRasterizerState(wireframeRaster);
    mDeferredWireframePSO.Finalize();

    // Forward HDR PSO (read-write depth for FR)
    mForwardPSO.SetRootSignature(mDrawRootSig);
    mForwardPSO.SetVertexShader(g_pGrassVS, sizeof(g_pGrassVS));
    mForwardPSO.SetPixelShader(g_pGrassForwardPS, sizeof(g_pGrassForwardPS));
    mForwardPSO.SetInputLayout(0, nullptr);
    mForwardPSO.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
    mForwardPSO.SetSampleMask(0xFFFFFFFF);
    mForwardPSO.SetRenderTargetFormats(1, &DefaultHDRColorFormat, g_SceneDepthBuffer.GetFormat());
    mForwardPSO.SetDepthStencilState(DepthStateReadWriteReversed);
    mForwardPSO.SetBlendState(BlendDisable);
    mForwardPSO.SetRasterizerState(RasterizerTwoSided);
    mForwardPSO.Finalize();

    // Forward HDR PSO (read-only depth for TBFR / CBFR after Z-prepass)
    mForwardReadOnlyDepthPSO = mForwardPSO;
    mForwardReadOnlyDepthPSO.SetDepthStencilState(DepthStateReadOnlyReversed);
    mForwardReadOnlyDepthPSO.Finalize();

    mForwardWireframePSO = mForwardReadOnlyDepthPSO;
    mForwardWireframePSO.SetRasterizerState(wireframeRaster);
    mForwardWireframePSO.Finalize();

    // Depth PrePass PSO (VS only, Reversed-Z)
    mDepthOnlyPSO.SetRootSignature(mDrawRootSig);
    mDepthOnlyPSO.SetVertexShader(g_pGrassVS, sizeof(g_pGrassVS));
    mDepthOnlyPSO.SetInputLayout(0, nullptr);
    mDepthOnlyPSO.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
    mDepthOnlyPSO.SetSampleMask(0xFFFFFFFF);
    mDepthOnlyPSO.SetRenderTargetFormats(0, nullptr, g_SceneDepthBuffer.GetFormat());
    mDepthOnlyPSO.SetDepthStencilState(DepthStateReadWriteReversed);
    mDepthOnlyPSO.SetBlendState(BlendDisable);
    mDepthOnlyPSO.SetRasterizerState(RasterizerTwoSided);
    mDepthOnlyPSO.Finalize();

    // Shadow Map Casting PSO (VS only, standard Z, D32_FLOAT)
    mShadowPSO.SetRootSignature(mDrawRootSig);
    mShadowPSO.SetVertexShader(g_pGrassShadowVS, sizeof(g_pGrassShadowVS));
    mShadowPSO.SetInputLayout(0, nullptr);
    mShadowPSO.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
    mShadowPSO.SetSampleMask(0xFFFFFFFF);
    mShadowPSO.SetRenderTargetFormats(0, nullptr, DXGI_FORMAT_D32_FLOAT);
    mShadowPSO.SetDepthStencilState(DepthStateReadWrite);
    mShadowPSO.SetBlendState(BlendDisable);
    mShadowPSO.SetRasterizerState(grassShadowRaster);
    mShadowPSO.Finalize();
}

void ProceduralGrass::BuildIndexBuffers()
{
    const wchar_t* names[kLODCount] = { L"Grass LOD0 IB", L"Grass LOD1 IB", L"Grass LOD2 IB" };
    for (uint32_t lod = 0; lod < kLODCount; ++lod)
    {
        auto indices = BuildBladeIndices(kLODSegments[lod]);
        const uint32_t numDwords = static_cast<uint32_t>((indices.size() * sizeof(uint16_t)) / sizeof(uint32_t));
        mLODIndexBuffers[lod].Create(names[lod], numDwords, sizeof(uint32_t), indices.data());
    }
}

void ProceduralGrass::Update(float DeltaTime, GraphicsContext* Context)
{
    mHasValidDispatch = false;

    if (!mInitialized || !mTerrain || !mSettings.Enabled || !GetVisible() || !Context)
    {
        return;
    }

    Scene* scene = EngineGlobal::gCurrentScene;
    if (!scene || !scene->GetCamera())
    {
        return;
    }

    // Pull committed ProceduralTerrain clipmap SRV table and ensure tiles are SRV-readable for CS
    mTerrain->FillGrassClipmapData(mClipmapData, Context);
    if (!mClipmapData.HasValidTiles)
    {
        return;
    }

    mPrevWindTime = mWindTime;
    if (!mSettings.PauseWind)
    {
        mWindTime += std::clamp(DeltaTime, 0.0f, 0.1f);
    }

    Camera* camera = scene->GetCamera();
    const XMFLOAT3 camPos = camera->GetPosition3f();
    const XMMATRIX viewProj = camera->GetView() * camera->GetProj();
    XMFLOAT4 frustumPlanes[6];
    ExtractFrustumPlanes(frustumPlanes, viewProj);

    // Clamp & compute snapped world scatter grid around camera
    const float spacing = std::clamp(mSettings.BladeSpacing, 0.18f, 2.0f);
    const float maxDist = std::clamp(mSettings.MaxRenderDist, 20.0f, 320.0f);
    const uint32_t rawGridDim = static_cast<uint32_t>(std::ceil((maxDist * 2.0f) / spacing)) + 2u;
    const uint32_t gridDim = std::clamp(rawGridDim, 16u, 1152u);
    mLastGridDim = gridDim;

    const float halfSpan = 0.5f * static_cast<float>(gridDim) * spacing;
    const float snappedOriginX = std::floor((camPos.x - halfSpan) / spacing) * spacing;
    const float snappedOriginZ = std::floor((camPos.z - halfSpan) / spacing) * spacing;

    const float windRad = XMConvertToRadians(mSettings.WindAngleDeg);

    // Populate GrassCBData
    memcpy(mCBData.FrustumPlanes, frustumPlanes, sizeof(frustumPlanes));
    memcpy(mCBData.ClipmapTileSRVs, mClipmapData.TileSRVs, sizeof(mCBData.ClipmapTileSRVs));
    memcpy(mCBData.ClipmapLevelOrigins, mClipmapData.LevelOrigins, sizeof(mCBData.ClipmapLevelOrigins));
    mCBData.ClipmapTileWorldSizes = XMFLOAT4(
        mClipmapData.TileWorldSizes[0],
        mClipmapData.TileWorldSizes[1],
        mClipmapData.TileWorldSizes[2],
        static_cast<float>(mClipmapData.HeightmapSize));

    mCBData.TerrainSyncParams0 = XMFLOAT4(
        mClipmapData.HeightScale,
        mClipmapData.TexScale,
        mClipmapData.DetailScale,
        mClipmapData.DetailFadeDistance);
    mCBData.TerrainSyncParams1 = XMFLOAT4(
        mClipmapData.DetailDisplacementScale,
        mClipmapData.SnowDisplacement,
        0.0f,
        0.0f);
    for (int i = 0; i < 5; ++i)
    {
        mCBData.TerrainLayerHeightSRVs[i] = XMINT4(mClipmapData.LayerHeightSRVIndices[i], 0, 0, 0);
    }

    mCBData.GridOriginXZ = XMFLOAT2(snappedOriginX, snappedOriginZ);
    mCBData.BladeSpacing = spacing;
    mCBData.GridDim = gridDim;

    mCBData.MaxRenderDist = maxDist;
    mCBData.LOD0Dist = std::clamp(mSettings.LOD0Dist, 5.0f, maxDist);
    mCBData.LOD1Dist = std::clamp(mSettings.LOD1Dist, mCBData.LOD0Dist + 5.0f, maxDist);
    mCBData.DensityFalloffStart = std::clamp(mSettings.DensityFalloffStart, 5.0f, maxDist);

    mCBData.MaxInstancesLOD0 = kMaxInstancesLOD[0];
    mCBData.MaxInstancesLOD1 = kMaxInstancesLOD[1];
    mCBData.MaxInstancesLOD2 = kMaxInstancesLOD[2];
    mCBData.MinGrassWeight = mSettings.MinGrassWeight;

    mCBData.MaxSlope = mSettings.MaxSlope;
    mCBData.MaxSnowWeight = mSettings.MaxSnowWeight;
    mCBData.BladeHeightMin = mSettings.BladeHeightMin;
    mCBData.BladeHeightMax = (std::max)(mSettings.BladeHeightMin + 0.05f, mSettings.BladeHeightMax);

    mCBData.BladeWidthMin = mSettings.BladeWidthMin;
    mCBData.BladeWidthMax = (std::max)(mSettings.BladeWidthMin + 0.005f, mSettings.BladeWidthMax);
    mCBData.BladeBendMin = mSettings.BladeBendMin;
    mCBData.BladeBendMax = (std::max)(mSettings.BladeBendMin + 0.02f, mSettings.BladeBendMax);

    mCBData.ClumpScale = mSettings.ClumpScale;
    mCBData.ClumpHeightInfluence = mSettings.ClumpHeightInfluence;
    mCBData.ClumpFacingInfluence = mSettings.ClumpFacingInfluence;
    mCBData.ClumpLeanPull = mSettings.ClumpLeanPull;

    mCBData.WindDirection = XMFLOAT2(std::cos(windRad), std::sin(windRad));
    mCBData.WindSpeed = mSettings.WindSpeed;
    mCBData.WindStrength = mSettings.WindStrength;
    mCBData.WindGustScale = mSettings.WindGustScale;
    mCBData.WindGustStrength = mSettings.WindGustStrength;
    mCBData.WindTurbulence = mSettings.WindTurbulence;
    mCBData.WindTime = mWindTime;
    mCBData.PrevWindTime = mPrevWindTime;

    mCBData.ViewThickening = mSettings.ViewThickening;
    mCBData.CurvedNormalStrength = mSettings.CurvedNormalStrength;
    mCBData.FarNormalBlendStart = mSettings.FarNormalBlendStart;

    mCBData.InteractorPosW = camPos;
    mCBData.InteractorRadius = mSettings.EnableInteraction ? mSettings.InteractorRadius : 0.0f;
    mCBData.InteractorStrength = mSettings.InteractorStrength;

    mCBData.TerrainColorBlend = mSettings.TerrainColorBlend;
    mCBData.SubsurfaceStrength = mSettings.SubsurfaceStrength;
    mCBData.Roughness = mSettings.Roughness;

    mCBData.BaseColor = mSettings.BaseColor;
    mCBData.TipAO = mSettings.TipAO;
    mCBData.TipColor = mSettings.TipColor;
    mCBData.DryPatchAmount = mSettings.DryPatchAmount;
    mCBData.DryColor = mSettings.DryColor;
    mCBData.WidthCompensation = mSettings.WidthCompensation;

    mCBData.TerrainGrassAlbedoSRV = mClipmapData.GrassAlbedoSRVIndex;
    mCBData.DebugVisMode = mSettings.DebugVisMode;
    mCBData.ShadowWidthScale = mSettings.ShadowWidthScale;

    DispatchScatter(Context->GetComputeContext(), scene->GetSceneView().mMainConstants);
    mHasValidDispatch = true;
}

void ProceduralGrass::DispatchScatter(ComputeContext& compute, const MainConstants& mainCB)
{
    ScopedTimer scatterTimer(L"Grass GPU Scatter & Cull", compute);

    compute.TransitionResource(mIndirectArgs, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    for (uint32_t lod = 0; lod < kLODCount; ++lod)
    {
        compute.TransitionResource(mBladeBuffers[lod], D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    compute.FlushResourceBarriers();

    compute.SetRootSignature(mScatterRootSig);
    compute.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Render::gTextureHeap.GetHeapPointer());
    compute.SetDynamicConstantBufferView(0, sizeof(MainConstants), &mainCB);
    compute.SetDynamicConstantBufferView(1, sizeof(GrassCBData), &mCBData);
    compute.SetBufferUAV(2, mIndirectArgs);
    compute.SetBufferUAV(3, mBladeBuffers[0]);
    compute.SetBufferUAV(4, mBladeBuffers[1]);
    compute.SetBufferUAV(5, mBladeBuffers[2]);
    compute.SetDescriptorTable(6, Render::gTextureHeap[MAXCUBESRVSIZE + COMMONSRVSIZE + COMMONUAVSIZE]);

    // 1. Reset indirect draw counts
    compute.SetPipelineState(mResetArgsPSO);
    compute.Dispatch(1, 1, 1);
    compute.InsertUAVBarrier(mIndirectArgs, true);

    // 2. Scatter, clump, frustum/habitat/distance cull & bucket into LOD0/LOD1/LOD2
    compute.SetPipelineState(mScatterPSO);
    compute.Dispatch2D(mCBData.GridDim, mCBData.GridDim, 8, 8);

    // Prepare buffers for graphics indirect draw + vertex pulling
    compute.TransitionResource(mIndirectArgs, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    for (uint32_t lod = 0; lod < kLODCount; ++lod)
    {
        compute.TransitionResource(mBladeBuffers[lod], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    compute.FlushResourceBarriers();
}

void ProceduralGrass::DrawLODRange(GraphicsContext& Context, uint32_t maxLODInclusive, bool shadowPass, uint32_t shadowCascade)
{
    Scene* scene = EngineGlobal::gCurrentScene;
    if (!scene)
    {
        return;
    }

    // Ensure GPU buffers are in readable / indirect-argument states
    Context.TransitionResource(mIndirectArgs, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    for (uint32_t lod = 0; lod <= maxLODInclusive && lod < kLODCount; ++lod)
    {
        Context.TransitionResource(mBladeBuffers[lod], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Context.TransitionResource(mLODIndexBuffers[lod], D3D12_RESOURCE_STATE_INDEX_BUFFER);
    }
    Context.FlushResourceBarriers();

    Context.SetRootSignature(mDrawRootSig);
    Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Render::gTextureHeap.GetHeapPointer());
    Context.SetDynamicConstantBufferView(0, sizeof(MainConstants), &scene->GetSceneView().mMainConstants);
    Context.SetDynamicConstantBufferView(1, sizeof(GrassCBData), &mCBData);
    Context.SetDescriptorTable(4, Render::gTextureHeap[COMMONSRVSIZE + COMMONUAVSIZE]);
    Context.SetDescriptorTable(5, Render::gTextureHeap[MAXCUBESRVSIZE + COMMONSRVSIZE + COMMONUAVSIZE]);
    Context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    for (uint32_t lod = 0; lod <= maxLODInclusive && lod < kLODCount; ++lod)
    {
        Context.SetConstants(2, lod, kLODSegments[lod], shadowCascade, shadowPass ? 1u : 0u);
        Context.SetBufferSRV(3, mBladeBuffers[lod]);
        Context.SetIndexBuffer(mLODIndexBuffers[lod].IndexBufferView(0, kLODIndexCounts[lod] * sizeof(uint16_t), false));
        Context.ExecuteIndirect(mDrawIndexedIndirectSig, mIndirectArgs, lod * sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), 1);
    }
}

void ProceduralGrass::DrawDepthOnly(GraphicsContext& Context)
{
    if (!mHasValidDispatch || !mSettings.Enabled || !GetVisible())
    {
        return;
    }

    Context.SetPipelineState(mDepthOnlyPSO);
    Context.SetDepthStencilTarget(g_SceneDepthBuffer.GetDSV());
    Context.SetViewportAndScissor(0, 0, g_SceneDepthBuffer.GetWidth(), g_SceneDepthBuffer.GetHeight());
    DrawLODRange(Context, kLODCount - 1, false, 0);
}

void ProceduralGrass::Draw(GraphicsContext& Context, GraphicsPSO* SpecificPSO)
{
    if (!mHasValidDispatch || !mSettings.Enabled || !GetVisible())
    {
        return;
    }

    const bool isWireframe = Render::gCommonProperty.IsWireframe;
    const bool isDeferred =
        Render::gRasterRenderPipelineType == RasterRenderPipelineType::TBDR ||
        Render::gRasterRenderPipelineType == RasterRenderPipelineType::CBDR;
    const bool isForwardPrepass =
        Render::gRasterRenderPipelineType == RasterRenderPipelineType::TBFR ||
        Render::gRasterRenderPipelineType == RasterRenderPipelineType::CBFR;

    GraphicsPSO* pso = nullptr;
    if (SpecificPSO)
    {
        pso = SpecificPSO;
    }
    else if (isDeferred)
    {
        pso = isWireframe ? &mDeferredWireframePSO : &mDeferredPSO;
    }
    else if (isForwardPrepass)
    {
        pso = isWireframe ? &mForwardWireframePSO : &mForwardReadOnlyDepthPSO;
    }
    else
    {
        pso = isWireframe ? &mForwardWireframePSO : &mForwardPSO;
    }

    Context.SetPipelineState(*pso);
    Context.SetViewportAndScissor(0, 0, g_SceneDepthBuffer.GetWidth(), g_SceneDepthBuffer.GetHeight());
    DrawLODRange(Context, kLODCount - 1, false, 0);
}

void ProceduralGrass::DrawShadow(GraphicsContext& Context, GraphicsPSO*)
{
    if (!mHasValidDispatch || !mSettings.Enabled || !mSettings.CastShadows || !GetVisible())
    {
        return;
    }

    const Scene* scene = EngineGlobal::gCurrentScene;
    const ShadowMap* sun = (scene && scene->m_pSunShadowCamera) ? scene->m_pSunShadowCamera->GetShadowMap() : nullptr;
    const uint32_t cascadeIndex = sun ? sun->GetActiveCascadeIndex() : 0u;

    // Only cast crisp grass shadows into near CSM cascades to preserve performance
    const uint32_t maxShadowCascade = mSettings.CastShadowCascade1 ? 1u : 0u;
    if (cascadeIndex > maxShadowCascade)
    {
        return;
    }

    // Transpose light VP to match HLSL mul(float4(posW, 1.0), gGrassShadowViewProj)
    XMStoreFloat4x4(&mCBData.ShadowViewProj, XMMatrixTranspose(XMLoadFloat4x4(&mCachedShadowVP)));

    Context.SetPipelineState(mShadowPSO);
    const uint32_t maxShadowLOD = (cascadeIndex == 0u) ? 1u : 1u;
    DrawLODRange(Context, maxShadowLOD, true, cascadeIndex);
}

void ProceduralGrass::DrawUI()
{
    if (!ImGui::CollapsingHeader("Procedural Grass", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }

    ImGui::Checkbox("Enable Grass", &mSettings.Enabled);
    ImGui::SameLine();
    ImGui::Checkbox("Cast CSM Shadows", &mSettings.CastShadows);
    if (mSettings.CastShadows)
    {
        ImGui::Checkbox("Cast Cascade 1 Shadows", &mSettings.CastShadowCascade1);
    }

    const char* debugModes[] = { "Lit (Default)", "LOD Levels", "Voronoi Clumps", "Wind Gust Waves" };
    ImGui::Combo("Debug View", &mSettings.DebugVisMode, debugModes, IM_ARRAYSIZE(debugModes));

    ImGui::Text("Scatter Grid: %u x %u  (Spacing: %.2fm, MaxDist: %.0fm)",
        mLastGridDim, mLastGridDim, mSettings.BladeSpacing, mSettings.MaxRenderDist);

    if (ImGui::TreeNode("Distribution & LOD"))
    {
        ImGui::SliderFloat("Blade Spacing (m)", &mSettings.BladeSpacing, 0.20f, 1.20f, "%.2f");
        ImGui::SliderFloat("Max Render Distance", &mSettings.MaxRenderDist, 40.0f, 300.0f, "%.0f m");
        ImGui::SliderFloat("LOD0 Distance", &mSettings.LOD0Dist, 10.0f, 100.0f, "%.0f m");
        ImGui::SliderFloat("LOD1 Distance", &mSettings.LOD1Dist, 25.0f, 200.0f, "%.0f m");
        ImGui::SliderFloat("Density Falloff Start", &mSettings.DensityFalloffStart, 10.0f, 160.0f, "%.0f m");
        ImGui::SliderFloat("Far Width Compensation", &mSettings.WidthCompensation, 0.0f, 2.5f, "%.2f");
        ImGui::SliderFloat("Min Grass Mask", &mSettings.MinGrassWeight, 0.02f, 0.80f, "%.2f");
        ImGui::SliderFloat("Max Terrain Slope", &mSettings.MaxSlope, 0.10f, 0.85f, "%.2f");
        ImGui::SliderFloat("Max Snow Weight", &mSettings.MaxSnowWeight, 0.02f, 0.80f, "%.2f");
        ImGui::TreePop();
    }

    if (ImGui::TreeNode("Blade Geometry & Clumping"))
    {
        ImGui::SliderFloat("Height Min", &mSettings.BladeHeightMin, 0.15f, 2.0f, "%.2f m");
        ImGui::SliderFloat("Height Max", &mSettings.BladeHeightMax, 0.25f, 3.0f, "%.2f m");
        ImGui::SliderFloat("Width Min", &mSettings.BladeWidthMin, 0.02f, 0.25f, "%.3f m");
        ImGui::SliderFloat("Width Max", &mSettings.BladeWidthMax, 0.03f, 0.35f, "%.3f m");
        ImGui::SliderFloat("Bend Min", &mSettings.BladeBendMin, 0.0f, 0.8f, "%.2f");
        ImGui::SliderFloat("Bend Max", &mSettings.BladeBendMax, 0.05f, 1.2f, "%.2f");
        ImGui::Separator();
        ImGui::SliderFloat("Voronoi Clump Scale", &mSettings.ClumpScale, 0.8f, 12.0f, "%.2f m");
        ImGui::SliderFloat("Clump Height Coherence", &mSettings.ClumpHeightInfluence, 0.0f, 1.0f);
        ImGui::SliderFloat("Clump Facing Coherence", &mSettings.ClumpFacingInfluence, 0.0f, 1.0f);
        ImGui::SliderFloat("Clump Radial Fan", &mSettings.ClumpLeanPull, 0.0f, 1.0f);
        ImGui::TreePop();
    }

    if (ImGui::TreeNode("Wind Field & Interaction"))
    {
        ImGui::Checkbox("Pause Wind", &mSettings.PauseWind);
        ImGui::SliderFloat("Wind Direction", &mSettings.WindAngleDeg, -180.0f, 180.0f, "%.0f deg");
        ImGui::SliderFloat("Wind Speed", &mSettings.WindSpeed, 0.0f, 12.0f, "%.2f");
        ImGui::SliderFloat("Wind Strength", &mSettings.WindStrength, 0.0f, 1.8f, "%.2f");
        ImGui::SliderFloat("Gust Wave Frequency", &mSettings.WindGustScale, 0.01f, 0.20f, "%.3f");
        ImGui::SliderFloat("Gust Amplitude", &mSettings.WindGustStrength, 0.0f, 2.5f, "%.2f");
        ImGui::SliderFloat("Tip Flutter", &mSettings.WindTurbulence, 0.0f, 0.6f, "%.2f");
        ImGui::Separator();
        ImGui::Checkbox("Camera Trample Bend", &mSettings.EnableInteraction);
        if (mSettings.EnableInteraction)
        {
            ImGui::SliderFloat("Trample Radius", &mSettings.InteractorRadius, 1.0f, 15.0f, "%.1f m");
            ImGui::SliderFloat("Trample Strength", &mSettings.InteractorStrength, 0.1f, 2.5f, "%.2f");
        }
        ImGui::TreePop();
    }

    if (ImGui::TreeNode("Shading & Palette"))
    {
        ImGui::ColorEdit3("Root Color", &mSettings.BaseColor.x);
        ImGui::ColorEdit3("Tip Color", &mSettings.TipColor.x);
        ImGui::ColorEdit3("Dry Straw Color", &mSettings.DryColor.x);
        ImGui::SliderFloat("Dry Patch Amount", &mSettings.DryPatchAmount, 0.0f, 1.0f);
        ImGui::SliderFloat("Terrain Color Blend", &mSettings.TerrainColorBlend, 0.0f, 1.0f);
        ImGui::SliderFloat("Subsurface SSS", &mSettings.SubsurfaceStrength, 0.0f, 2.0f);
        ImGui::SliderFloat("Cuticle Roughness", &mSettings.Roughness, 0.15f, 0.90f);
        ImGui::SliderFloat("Root AO Floor", &mSettings.TipAO, 0.05f, 0.80f);
        ImGui::SliderFloat("View Edge Thickening", &mSettings.ViewThickening, 0.0f, 1.5f);
        ImGui::SliderFloat("Curved Blade Normal", &mSettings.CurvedNormalStrength, 0.0f, 0.9f);
        ImGui::SliderFloat("Far Normal Blend Start", &mSettings.FarNormalBlendStart, 10.0f, 180.0f, "%.0f m");
        ImGui::SliderFloat("Shadow Width Scale", &mSettings.ShadowWidthScale, 0.5f, 2.5f);
        ImGui::TreePop();
    }
}
