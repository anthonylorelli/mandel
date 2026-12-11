#include "PerturbLdsBlaCommon.hlsli"

[numthreads(512, 1, 1)]
void main(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    uint sharedLim = LoadLdsOrbit512(gi);
    GroupMemoryBarrierWithGroupSync();

    uint activeTotal = (subpixelTotal == 0xFFFFFFFFu) ? (SubpixelCountSrv[0] * 4u) : subpixelTotal;
    uint sIdx = (gid.y * 32768u + gid.x) * 512u + gi;
    if (sIdx >= activeTotal) return;
    uint pix = SubpixelIndices[sIdx >> 2];
    uint px, py, kx, ky;
    DecodeSubpixelCorner(pix, sIdx & 3u, width, px, py, kx, ky);
    OutSubpixelsFlat[sIdx] = EvalPerturbLdsBla(ColCoords[px * 3u + kx], RowCoords[py * 3u + ky], sharedLim);
}
