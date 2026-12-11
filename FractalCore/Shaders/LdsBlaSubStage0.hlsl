#include "PerturbLdsBlaCommon.hlsli"

[numthreads(512, 1, 1)]
void main(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    uint sharedLim = LoadLdsOrbit512(gi);
    GroupMemoryBarrierWithGroupSync();

    uint totalRays = SubpixelCountSrv[0] * 4u;
    uint rem = (totalRays > subRayOffset) ? (totalRays - subRayOffset) : 0u;
    uint batchRays = (subpixelTotal == 0xFFFFFFFFu) ? rem : min(rem, subpixelTotal);
    uint localIdx = (gid.y * 32768u + gid.x) * 512u + gi;
    bool valid = (localIdx < batchRays);
    bool keepAlive = false;
    uint sIdx = subRayOffset + localIdx;

    if (valid)
    {
        uint pix = SubpixelIndices[sIdx >> 2];
        uint px, py, kx, ky;
        DecodeSubpixelCorner(pix, sIdx & 3u, width, px, py, kx, ky);
        float dx = 0.0f, dy = 0.0f;
        uint m = 0u, iter = 0u;
        float chkDx = 1e30f, chkDy = 1e30f;
        uint rebasePeriod = 4u, rebasesSince = 0u;
        float res = -1.0f;
        bool done = StepPerturbLdsBla(ColCoords[px * 3u + kx], RowCoords[py * 3u + ky], sharedLim, stageIterLimit,
            dx, dy, m, iter, chkDx, chkDy, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutSubpixelsFlat[sIdx] = res;
        }
        else
        {
            GpuPerturbState st;
            st.x = dx; st.y = dy; st.exp = 0; st.m = m; st.iter = iter;
            ActiveState[localIdx] = st;
            GpuPerturbCycleState cyc;
            cyc.chkX = chkDx; cyc.chkY = chkDy; cyc.chkExp = 0;
            cyc.periodAndSince = (rebasePeriod << 16) | (rebasesSince & 0xFFFFu);
            ActiveCycle[localIdx] = cyc;
            keepAlive = true;
        }
    }

    COMPACT_GROUP_APPEND(keepAlive, sIdx, gi, s_groupCount, s_groupBase, OutActiveCount, OutActiveIndices)
}
