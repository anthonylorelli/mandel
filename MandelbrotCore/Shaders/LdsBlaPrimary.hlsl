#include "PerturbLdsBlaCommon.hlsli"

[numthreads(32, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    uint sharedLim = LoadLdsOrbit512(gi);
    GroupMemoryBarrierWithGroupSync();

    uint py = tid.y + rowOffset;
    if (tid.x >= width || py >= height) return;
    if (tid.x >= skipX0 && tid.x < skipX1 && py >= skipY0 && py < skipY1) return;
    OutIters[(tid.y + outRowOffset) * width + tid.x] =
        EvalPerturbLdsBla(ColCoords[tid.x * 3u + 1u], RowCoords[py * 3u + 1u], sharedLim);
}
