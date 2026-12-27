#include "GrassCommon.hlsli"

// Stores 3 D3D12_DRAW_INDEXED_ARGUMENTS structs (5 uints = 20 bytes each -> 60 bytes total)
// Offset 0:  LOD0 (IndexCountPerInstance=39, InstanceCount=0, 0, 0, 0)
// Offset 20: LOD1 (IndexCountPerInstance=15, InstanceCount=0, 0, 0, 0)
// Offset 40: LOD2 (IndexCountPerInstance=9,  InstanceCount=0, 0, 0, 0)
RWByteAddressBuffer gIndirectArgs : register(u0);

[numthreads(1, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    // LOD0 DrawIndexedInstanced args
    gIndirectArgs.Store(0,  GRASS_LOD0_INDICES);
    gIndirectArgs.Store(4,  0);
    gIndirectArgs.Store(8,  0);
    gIndirectArgs.Store(12, 0);
    gIndirectArgs.Store(16, 0);

    // LOD1 DrawIndexedInstanced args
    gIndirectArgs.Store(20, GRASS_LOD1_INDICES);
    gIndirectArgs.Store(24, 0);
    gIndirectArgs.Store(28, 0);
    gIndirectArgs.Store(32, 0);
    gIndirectArgs.Store(36, 0);

    // LOD2 DrawIndexedInstanced args
    gIndirectArgs.Store(40, GRASS_LOD2_INDICES);
    gIndirectArgs.Store(44, 0);
    gIndirectArgs.Store(48, 0);
    gIndirectArgs.Store(52, 0);
    gIndirectArgs.Store(56, 0);
}
