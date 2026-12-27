#pragma once
#include "Engine/EngineUtility.h"
#include "Graphics/GraphicsCore.h"
#include "Graphics/CommandContext.h"
#include "Graphics/PipelineState.h"
#include "Graphics/RootSignature.h"
#include "Misc/ConstantBuffer.h"

// Forward declaration
struct ClipmapTile;

class TerrainNoiseGenerator
{
public:
    TerrainNoiseGenerator(
        ID3D12Device* Device,
        ID3D12GraphicsCommandList* CmdList,
        const ProceduralTerrainInitInfo& Info);

    ~TerrainNoiseGenerator();

    // Generate height + normal + material weights for a list of dirty tiles
    void GenerateTiles(
        ComputeContext& Context,
        const vector<ClipmapTile*>& DirtyTiles,
        const XMFLOAT3& CameraPos,
        float BaseCellSize);

    void SetSeed(UINT Seed) { mSeed = Seed; }
    void SetHeightScale(float Scale) { mHeightScale = Scale; }
    void SetLandform(const TerrainLandformSettings& Settings) { mNoiseCBData.Landform = Settings; }
    void SetNoiseLayers(const TerrainNoiseLayerSettings* Layers, UINT Count);
    void SetMaterialMaskParams(
        float SnowHeight,
        float SnowCoverage,
        float StoneSlope,
        float GrassCoverage,
        float GrassPatchiness,
        float GrassMaxSlope,
        float GrassMoistureBias);

    // Get root signature for PSO creation
    RootSignature& GetRootSignature() { return mRootSig; }

private:
    void BuildRootSignature(ID3D12Device* Device);
    void BuildPipelineState(ID3D12Device* Device, ID3D12GraphicsCommandList* CmdList);
    void CreateConstantBuffer();

    ID3D12Device* mDevice = nullptr;

    // Pipeline
    RootSignature    mRootSig;
    ComputePSO       mComputePSO;

    // Constant buffer (uploaded per tile via ring buffer)
    ComPtr<ID3D12Resource>          mConstantBuffer;
    ProceduralTerrainNoiseCB        mNoiseCBData;
    D3D12_GPU_VIRTUAL_ADDRESS       mConstantBufferGPU = 0;
    uint8_t*                        mMappedCB = nullptr;

    // Parameters
    UINT    mSeed           = 42;
    float   mHeightScale    = 200.0f;
    TerrainNoiseLayerSettings mNoiseLayers[kTerrainNoiseMaxLayers];
    float   mSnowHeight     = 150.0f;
    float   mSnowTransition = 20.0f;
    float   mSnowCoverage   = 1.0f;
    float   mStoneSlope     = 0.6f;
    float   mStoneTransition = 0.15f;
    float   mGrassCoverage = 1.0f;
    float   mGrassPatchiness = 0.55f;
    float   mGrassMaxSlope = 0.35f;
    float   mGrassMoistureBias = 0.45f;
    UINT    mTileSize       = 64;
    UINT    mHeightmapSize  = 256;
};
