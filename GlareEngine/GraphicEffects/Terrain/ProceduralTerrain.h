#pragma once
#include <cstdint>
#include <unordered_set>
#include "Misc/RenderObject.h"
#include "Misc/ConstantBuffer.h"
#include "Engine/EngineUtility.h"
#include "Engine/Camera.h"
#include "Graphics/TextureManager.h"
#include "Graphics/RootSignature.h"
#include "Graphics/PipelineState.h"
#include "Graphics/Render.h"
#include "Engine/SceneQuadtreeCulling.h"
#include "TerrainClipmap.h"
#include "TerrainNoiseGenerator.h"

struct TerrainGrassClipmapData
{
    static constexpr UINT kMaxLevels = 3;
    static constexpr UINT kTilesPerLevel = 25; // 5x5 clipmap ring per level

    XMINT4 TileSRVs[kMaxLevels * kTilesPerLevel] = {}; // x=HeightSRV, y=NormalSRV, z=WeightSRV, w=Valid
    XMINT4 LevelOrigins[kMaxLevels] = {};              // xy=grid origin, z=initialized, w=unused
    float  TileWorldSizes[kMaxLevels] = {};
    UINT   HeightmapSize = 256;
    float  HeightScale = 500.0f;
    float  TexScale = 200.0f;
    float  DetailScale = 20.0f;
    float  DetailFadeDistance = 500.0f;
    float  DetailDisplacementScale = 0.0f;
    float  SnowDisplacement = 0.0f;
    int    GrassAlbedoSRVIndex = -1;
    int    LayerHeightSRVIndices[5] = { -1, -1, -1, -1, -1 };
    bool   HasValidTiles = false;
};

class ProceduralTerrain :
    public RenderObject
{
public:
    ProceduralTerrain(
        ID3D12GraphicsCommandList* CmdList,
        const ProceduralTerrainInitInfo& Info);
    ~ProceduralTerrain();

    void Update(float dt, GraphicsContext* Context = nullptr) override;
    void InitMaterial() override;
    void Draw(GraphicsContext& Context, GraphicsPSO* SpecificPSO = nullptr) override;
    void DrawShadow(GraphicsContext& Context, GraphicsPSO* SpecificShadowPSO = nullptr) override;
    void DrawDepthOnly(GraphicsContext& Context);
    void DrawUI() override;
    void ApplyLandformPreset(TerrainLandformPreset preset);

    float GetHeight(float x, float z) const;
    void FillGrassClipmapData(TerrainGrassClipmapData& outData, CommandContext* Context = nullptr);

private:
    void BuildRootSignature();
    void BuildPipelineState(ID3D12GraphicsCommandList* CmdList);
    void LoadMaterialTextures(ID3D12GraphicsCommandList* CmdList);
    void UpdateConstantBuffer();
    void UpdateCulling(GraphicsContext* Context);
    void QueryVisibleTiles(const XMFLOAT4 FrustumPlanes[6], vector<ClipmapTile*>& VisibleTiles);
    const vector<ClipmapTile*>& GetMainRenderTiles() const;
    void RebuildCommittedRenderState();
    bool IsCommittedLevelInitialized(UINT Level) const;
    XMINT2 GetCommittedLevelOrigin(UINT Level) const;
    bool IsCoveredByCommittedFinerLevel(const ClipmapTile* Tile) const;
    void SetupCommittedFinerLevelCoverage(const ClipmapTile* Tile, ProceduralTerrainConstants& Constants) const;
    void UpdateCullingDebugTexture(GraphicsContext* Context);
    void EnsureCullingDebugTextureResources();
    D3D12_CPU_DESCRIPTOR_HANDLE GetCullingDebugSRV() const { return mCullingDebugSRV; }
    bool HasCullingDebugTexture() const { return mCullingDebugTextureValid && mCullingDebugTextureResource != nullptr && mCullingDebugSRV.ptr != D3D12_GPU_VIRTUAL_ADDRESS_UNKNOWN; }
    void ComputeSkirtFlags(const ClipmapTile* tile);
    void ComputeSkirtFlagsFor(const ClipmapTile* tile, ProceduralTerrainConstants& outConstants);
    void InitializeLegacyLayers();
    void DrawLandformUI();
    uint64_t ComputeLandformStateHash() const;
    uint64_t ComputeNoiseLayerStateHash() const;

    // Subsystems
    unique_ptr<TerrainClipmap>          mClipmap;
    unique_ptr<TerrainNoiseGenerator>   mNoiseGen;

    // Render pipeline
    RootSignature   mTerrainRootSig;
    GraphicsPSO     mTerrainPSO;
    GraphicsPSO     mTerrainDeferredPSO;
    GraphicsPSO     mTerrainShadowPSO;          // Z-prepass (reversed depth, scene depth buffer)
    GraphicsPSO     mTerrainCastShadowPSO;      // Shadow map pass (standard depth, D32 shadow buffer)
    GraphicsPSO     mTerrainCastShadowLowBiasPSO;
    GraphicsPSO     mTerrainPSO_Wireframe;
    GraphicsPSO     mTerrainDeferredPSO_Wireframe;
    GraphicsPSO     mTerrainShadowPSO_Wireframe;

    // Constant buffer (main pass ring buffer)
    ProceduralTerrainConstants mConstants;
    ComPtr<ID3D12Resource>     mConstantBuffer;
    D3D12_GPU_VIRTUAL_ADDRESS  mCBGPU = 0;
    uint8_t*                   mMappedCB = nullptr;

    // Shadow pass constants are uploaded per draw through the command context allocator.
    ProceduralTerrainConstants mShadowConstants;

    // Material layer SRV indices: [layer][albedo, normal, roughness, metallic, AO]
    int mLayerSRVIndices[5][5] = {};
    // Per-layer height map SRV indices for height-based blending
    int mLayerHeightSRVIndices[5] = { -1, -1, -1, -1, -1 };

    // Init info
    ProceduralTerrainInitInfo mInitInfo;

    // Cached shadow VP matrix (set by Scene before shadow pass)
    XMFLOAT4X4      mCachedShadowVP = MathHelper::Identity4x4();

    // Shared geometry
    ComPtr<ID3D12Resource> mVertexBuffer;
    ComPtr<ID3D12Resource> mIndexBuffer;
    ComPtr<ID3D12Resource> mVBUploader;
    ComPtr<ID3D12Resource> mIBUploader;
    UINT mIndexCount = 0;
    UINT mVertexStride = 0;

    // ImGui parameters
    TerrainLandformPreset mPreset;
    TerrainLandformSettings mLandform;
    uint64_t mPresetStateHash = 0;
    float mHeightScaleUI = 500.0f;
    float mDetailDisplacementScaleUI = 0.0f;
    float mSnowHeightUI = 150.0f;
    float mSnowCoverageUI = 1.0f;
    float mStoneSlopeUI = 0.6f;
    float mSnowDisplacementUI = 0.0f;
    float mGrassCoverageUI = 1.0f;
    float mGrassPatchinessUI = 0.55f;
    float mGrassMaxSlopeUI = 0.35f;
    float mGrassMoistureBiasUI = 0.45f;
    float mTexScaleUI = 200.0f;
    float mRoughnessScaleUI = 9.0f;
    float mStochasticStrengthUI = 0.0f;
    float mMaxTessFactorUI = 4.0f;
    float mMaxTessDistUI = 500.0f;
    float mTessScaleUI = 1.0f;
    TerrainNoiseLayerSettings mNoiseLayersUI[kTerrainNoiseMaxLayers];

    // Detail texture parameters
    float mDetailScaleUI = 20.0f;
    float mDetailFadeDistanceUI = 500.0f;
    bool  mUseHeightBlendUI = true;
    bool  mUseParallaxUI = true;
    bool  mUseTriplanarUI = true;
    float mParallaxHeightScaleUI = 0.1f;
    int   mTileGenerationBudgetUI = 8;
    bool  mTerrainTilesReadyForRender = false;
    uint32_t mPendingTileGenerationCount = 0;
    uint32_t mGeneratedTileCountThisFrame = 0;
    vector<ClipmapTile*> mTileGenerationBatch;
    vector<ClipmapTile*> mPendingTileCommitQueue;
    vector<ClipmapTile*> mCommittedRenderTiles;
    vector<XMINT2> mCommittedLevelOrigins;
    vector<bool> mCommittedLevelInitialized;

    // Debug: render only a specific LOD level (-1 = all)
    int mDebugLODLevel = -1;
    bool mEnableQuadtreeCullingUI = true;
    bool mShowCullingDebugTextureUI = true;
    int mCullingMaxDepthUI = 6;
    int mCullingMaxItemsPerLeafUI = 4;
    float mCullingMinHeightUI = -300.0f;
    float mCullingMaxHeightUI = 600.0f;
    float mCullingHeightPaddingUI = 0.0f;

    // Scene-independent quadtree culling data.
    struct CullingTileState
    {
        const ClipmapTile* Tile = nullptr;
        XMINT2 GridCoord = { 0, 0 };
        XMINT2 RenderGridCoord = { 0, 0 };
        int LODLevel = 0;
        bool HasHeightMap = false;
        bool HasGeneratedContent = false;
    };

    SceneQuadtreeCulling mCullingTree;
    vector<SceneCullingItem> mCullingItems;
    vector<ClipmapTile*> mVisibleTiles;
    vector<const SceneCullingItem*> mVisibleCullingItems;
    unordered_set<const ClipmapTile*> mVisibleTileSet;
    vector<uint32_t> mCullingDebugPixels;
    SceneCullingBounds mCullingWorldBounds;
    ComPtr<ID3D12Resource> mCullingDebugTextureResource;
    D3D12_CPU_DESCRIPTOR_HANDLE mCullingDebugSRV = { D3D12_GPU_VIRTUAL_ADDRESS_UNKNOWN };
    bool mCullingDebugTextureValid = false;
    vector<CullingTileState> mPrevCullingTileStates;
    XMFLOAT4 mPrevCullingFrustumPlanes[6] = {};
    bool mHasPrevCullingFrustum = false;
    bool mPrevEnableQuadtreeCullingUI = true;
    bool mPrevShowCullingDebugTextureUI = true;
    int mPrevDebugLODLevel = -1;
    int mPrevCullingMaxDepthUI = 6;
    int mPrevCullingMaxItemsPerLeafUI = 4;
    float mPrevCullingHeightScaleUI = 2000.0f;
    float mPrevCullingDetailDisplacementScaleUI = -1.0f;
    float mPrevCullingSnowDisplacementUI = 0.0f;
    float mPrevCullingMinHeightUI = -300.0f;
    float mPrevCullingMaxHeightUI = 600.0f;
    float mPrevCullingHeightPaddingUI = 0.0f;

    // Tracked previous-frame noise params to detect changes and trigger regeneration
    float mPrevHeightScale = 2000.0f;
    uint64_t mPrevNoiseLayerStateHash = 0;


    // Cached main pass CB data (set by Scene before Draw)
    const void* mMainCBData = nullptr;
    uint32_t mMainCBSize = 0;

    // Lake shoreline wetness state (synced from Scene's Lake each frame)
    XMFLOAT4 mLakeWaterParams = { 0.0f, 3.0f, 1.0f, 0.0f };
    XMFLOAT4 mLakeWaveParams  = { 0.0f, 0.15f, 0.0f, 0.0f };
public:
    void CacheMainCBData(const void* data, uint32_t size)
    {
        mMainCBData = data;
        mMainCBSize = size;
    }
    void SetLakeWetnessParams(float waterLevel, float wetBandHeight, float wetStrength, bool enabled, float time, float waveAmp)
    {
        mLakeWaterParams = { waterLevel, wetBandHeight, wetStrength, enabled ? 1.0f : 0.0f };
        mLakeWaveParams = { time, waveAmp, 0.0f, 0.0f };
    }
    void CacheShadowVP(const XMFLOAT4X4& shadowVP) override { mCachedShadowVP = shadowVP; }
};
