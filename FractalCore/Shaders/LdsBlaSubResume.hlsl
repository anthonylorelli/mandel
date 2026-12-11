#include "PerturbLdsBlaCommon.hlsli"

[numthreads(512, 1, 1)]
void main(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    uint sharedLim = LoadLdsOrbit512(gi);
    GroupMemoryBarrierWithGroupSync();

    uint activeTotal = SubpixelCountSrv[0];
    uint activeIdx = (gid.y * 32768u + gid.x) * 512u + gi;
    bool valid = (activeIdx < activeTotal);
    bool keepAlive = false;
    uint sIdx = 0u;

    if (valid)
    {
        sIdx = SubpixelIndices[activeIdx];
        uint localIdx = sIdx - subRayOffset;
        uint pix = SubpixelPixels[sIdx >> 2];
        uint px, py, kx, ky;
        DecodeSubpixelCorner(pix, sIdx & 3u, width, px, py, kx, ky);
        GpuPerturbState st = ActiveState[localIdx];
        GpuPerturbCycleState cyc = ActiveCycle[localIdx];
        float dx = st.x, dy = st.y;
        uint m = st.m, iter = st.iter;
        float chkDx = cyc.chkX, chkDy = cyc.chkY;
        uint rebasePeriod = max(4u, cyc.periodAndSince >> 16);
        uint rebasesSince = cyc.periodAndSince & 0xFFFFu;
        float res = -1.0f;
        bool done = StepPerturbLdsBla(ColCoords[px * 3u + kx], RowCoords[py * 3u + ky], sharedLim, stageIterLimit,
            dx, dy, m, iter, chkDx, chkDy, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutSubpixelsFlat[sIdx] = res;
        }
        else
        {
            st.x = dx; st.y = dy; st.m = m; st.iter = iter;
            ActiveState[localIdx] = st;
            cyc.chkX = chkDx; cyc.chkY = chkDy; cyc.chkExp = 0;
            cyc.periodAndSince = (rebasePeriod << 16) | (rebasesSince & 0xFFFFu);
            ActiveCycle[localIdx] = cyc;
            keepAlive = true;
        }
    }

    if (stageIterLimit < maxIter)
    {
        COMPACT_GROUP_APPEND(keepAlive, sIdx, gi, s_groupCount, s_groupBase, OutActiveCount, OutActiveIndices)
    }
}
