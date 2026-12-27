#pragma once

#include <cstdint>
#include "Misc/RenderObject.h"
#include "Misc/ConstantBuffer.h"
#include "Graphics/RootSignature.h"
#include "Graphics/PipelineState.h"
#include "Graphics/GPUBuffer.h"
#include "Graphics/CommandSignature.h"
#include "Terrain/ProceduralTerrain.h"

struct ProceduralGrassSettings
{
    bool  Enabled               = true;
    bool  CastShadows           = true;
    bool  CastShadowCascade1    = false;
    bool  EnableInteraction     = true;
    bool  PauseWind             = false;

    // Distribution & LOD
    float BladeSpacing          = 0.34f;
    float MaxRenderDist         = 185.0f;
    float LOD0Dist              = 38.0f;
    float LOD1Dist              = 95.0f;
    float DensityFalloffStart   = 42.0f;
    float WidthCompensation     = 1.15f;

    // Habitat mask (syncs with ProceduralTerrain material weights)
    float MinGrassWeight        = 0.12f;
    float MaxSlope              = 0.42f;
    float MaxSnowWeight         = 0.25f;

    // Blade geometry (meters)
    float BladeHeightMin        = 0.55f;
    float BladeHeightMax        = 1.35f;
    float BladeWidthMin         = 0.055f;
    float BladeWidthMax         = 0.115f;
    float BladeBendMin          = 0.18f;
    float BladeBendMax          = 0.58f;

    // Voronoi clumping (Ghost of Tsushima style)
    float ClumpScale            = 3.2f;
    float ClumpHeightInfluence  = 0.65f;
    float ClumpFacingInfluence  = 0.60f;
    float ClumpLeanPull         = 0.35f;

    // Multi-scale wind field
    float WindAngleDeg          = 32.0f;
    float WindSpeed             = 3.4f;
    float WindStrength          = 0.52f;
    float WindGustScale         = 0.065f;
    float WindGustStrength      = 1.15f;
    float WindTurbulence        = 0.18f;

    // Shading & anti-aliasing
    float ViewThickening        = 0.75f;
    float CurvedNormalStrength  = 0.45f;
    float FarNormalBlendStart   = 55.0f;
    float TerrainColorBlend     = 0.68f;
    float SubsurfaceStrength    = 0.85f;
    float Roughness             = 0.42f;
    float TipAO                 = 0.28f;
    float DryPatchAmount        = 0.55f;
    float ShadowWidthScale      = 1.25f;

    // Interactive trampling around camera/player
    float InteractorRadius      = 4.5f;
    float InteractorStrength    = 1.15f;

    // Palette
    XMFLOAT3 BaseColor          = { 0.055f, 0.145f, 0.032f };
    XMFLOAT3 TipColor           = { 0.245f, 0.435f, 0.095f };
    XMFLOAT3 DryColor           = { 0.460f, 0.385f, 0.155f };

    // Debug visualization: 0=Off, 1=LOD, 2=Voronoi Clumps, 3=Wind Gusts
    int DebugVisMode            = 0;
};

class ProceduralGrass : public RenderObject
{
public:
    explicit ProceduralGrass(ProceduralTerrain* terrain);
    ~ProceduralGrass();

    void Update(float DeltaTime, GraphicsContext* Context = nullptr) override;
    void Draw(GraphicsContext& Context, GraphicsPSO* SpecificPSO = nullptr) override;
    void DrawShadow(GraphicsContext& Context, GraphicsPSO* SpecificShadowPSO = nullptr) override;
    void DrawDepthOnly(GraphicsContext& Context) override;
    void CacheShadowVP(const XMFLOAT4X4& shadowVP) override { mCachedShadowVP = shadowVP; }
    void DrawUI() override;

    ProceduralGrassSettings& GetSettings() { return mSettings; }
    const ProceduralGrassSettings& GetSettings() const { return mSettings; }

private:
    static constexpr uint32_t kLODCount           = 3;
    static constexpr uint32_t kLODSegments[3]     = { 7, 3, 2 };
    static constexpr uint32_t kLODIndexCounts[3]  = { 39, 15, 9 };
    static constexpr uint32_t kMaxInstancesLOD[3] = { 262144, 393216, 393216 };
    static constexpr uint32_t kBladeInstanceBytes = 64;

    __declspec(align(16)) struct GrassCBData
    {
        XMFLOAT4X4 ShadowViewProj = MathHelper::Identity4x4();
        XMFLOAT4   FrustumPlanes[6] = {};

        XMINT4     ClipmapTileSRVs[TerrainGrassClipmapData::kMaxLevels * TerrainGrassClipmapData::kTilesPerLevel] = {};
        XMINT4     ClipmapLevelOrigins[TerrainGrassClipmapData::kMaxLevels] = {};
        XMFLOAT4   ClipmapTileWorldSizes = {};

        XMFLOAT4   TerrainSyncParams0 = {};
        XMFLOAT4   TerrainSyncParams1 = {};
        XMINT4     TerrainLayerHeightSRVs[5] = {};

        XMFLOAT2   GridOriginXZ = { 0.0f, 0.0f };
        float      BladeSpacing = 0.34f;
        uint32_t   GridDim = 0;

        float      MaxRenderDist = 185.0f;
        float      LOD0Dist = 38.0f;
        float      LOD1Dist = 95.0f;
        float      DensityFalloffStart = 42.0f;

        uint32_t   MaxInstancesLOD0 = kMaxInstancesLOD[0];
        uint32_t   MaxInstancesLOD1 = kMaxInstancesLOD[1];
        uint32_t   MaxInstancesLOD2 = kMaxInstancesLOD[2];
        float      MinGrassWeight = 0.12f;

        float      MaxSlope = 0.42f;
        float      MaxSnowWeight = 0.25f;
        float      BladeHeightMin = 0.55f;
        float      BladeHeightMax = 1.35f;

        float      BladeWidthMin = 0.055f;
        float      BladeWidthMax = 0.115f;
        float      BladeBendMin = 0.18f;
        float      BladeBendMax = 0.58f;

        float      ClumpScale = 3.2f;
        float      ClumpHeightInfluence = 0.65f;
        float      ClumpFacingInfluence = 0.60f;
        float      ClumpLeanPull = 0.35f;

        XMFLOAT2   WindDirection = { 0.848f, 0.530f };
        float      WindSpeed = 3.4f;
        float      WindStrength = 0.52f;

        float      WindGustScale = 0.065f;
        float      WindGustStrength = 1.15f;
        float      WindTurbulence = 0.18f;
        float      WindTime = 0.0f;

        float      PrevWindTime = 0.0f;
        float      ViewThickening = 0.75f;
        float      CurvedNormalStrength = 0.45f;
        float      FarNormalBlendStart = 55.0f;

        XMFLOAT3   InteractorPosW = { 0.0f, 0.0f, 0.0f };
        float      InteractorRadius = 0.0f;

        float      InteractorStrength = 1.15f;
        float      TerrainColorBlend = 0.68f;
        float      SubsurfaceStrength = 0.85f;
        float      Roughness = 0.42f;

        XMFLOAT3   BaseColor = { 0.055f, 0.145f, 0.032f };
        float      TipAO = 0.28f;

        XMFLOAT3   TipColor = { 0.245f, 0.435f, 0.095f };
        float      DryPatchAmount = 0.55f;

        XMFLOAT3   DryColor = { 0.460f, 0.385f, 0.155f };
        float      WidthCompensation = 1.15f;

        int        TerrainGrassAlbedoSRV = -1;
        int        DebugVisMode = 0;
        float      ShadowWidthScale = 1.25f;
        float      PadGrassEnd = 0.0f;
    };

    static_assert(sizeof(GrassCBData) == 1776, "GrassCBData must match GrassCB HLSL layout");

    void Initialize();
    void BuildRootSignatures();
    void BuildPipelineStates();
    void BuildIndexBuffers();
    void DispatchScatter(ComputeContext& compute, const MainConstants& mainCB);
    void DrawLODRange(GraphicsContext& Context, uint32_t maxLODInclusive, bool shadowPass, uint32_t shadowCascade);

    ProceduralTerrain*      mTerrain = nullptr;
    ProceduralGrassSettings mSettings;
    TerrainGrassClipmapData mClipmapData;
    GrassCBData             mCBData;
    XMFLOAT4X4              mCachedShadowVP = MathHelper::Identity4x4();

    // Pipelines
    RootSignature           mScatterRootSig;
    RootSignature           mDrawRootSig;
    ComputePSO              mResetArgsPSO{ L"Grass Reset Args CS" };
    ComputePSO              mScatterPSO{ L"Grass Scatter CS" };

    GraphicsPSO             mDeferredPSO{ L"Grass Deferred PSO" };
    GraphicsPSO             mDeferredWireframePSO{ L"Grass Deferred Wireframe PSO" };
    GraphicsPSO             mForwardPSO{ L"Grass Forward PSO" };
    GraphicsPSO             mForwardReadOnlyDepthPSO{ L"Grass Forward ReadOnlyDepth PSO" };
    GraphicsPSO             mForwardWireframePSO{ L"Grass Forward Wireframe PSO" };
    GraphicsPSO             mDepthOnlyPSO{ L"Grass DepthOnly PSO" };
    GraphicsPSO             mShadowPSO{ L"Grass Shadow PSO" };

    CommandSignature        mDrawIndexedIndirectSig{ 1 };

    // GPU buffers
    IndirectArgsBuffer      mIndirectArgs;
    StructuredBuffer        mBladeBuffers[kLODCount];
    ByteAddressBuffer       mLODIndexBuffers[kLODCount];

    float                   mWindTime = 0.0f;
    float                   mPrevWindTime = 0.0f;
    uint32_t                mLastGridDim = 0;
    bool                    mInitialized = false;
    bool                    mHasValidDispatch = false;
};
