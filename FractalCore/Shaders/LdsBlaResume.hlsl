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
    uint pix = 0u;

    if (valid)
    {
        pix = SubpixelIndices[activeIdx];
        uint py = pix / width;
        uint px = pix - py * width;
        GpuPerturbState st = ActiveState[pix];
        GpuPerturbCycleState cyc = ActiveCycle[pix];
        float dx = st.x, dy = st.y;
        uint m = st.m, iter = st.iter;
        float chkDx = cyc.chkX, chkDy = cyc.chkY;
        uint rebasePeriod = max(4u, cyc.periodAndSince >> 16);
        uint rebasesSince = cyc.periodAndSince & 0xFFFFu;
        float res = -1.0f;
        bool done = StepPerturbLdsBla(ColCoords[px * 3u + 1u], RowCoords[py * 3u + 1u], sharedLim, stageIterLimit,
            dx, dy, m, iter, chkDx, chkDy, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutIters[pix] = res;
        }
        else
        {
            st.x = dx; st.y = dy; st.m = m; st.iter = iter;
            ActiveState[pix] = st;
            cyc.chkX = chkDx; cyc.chkY = chkDy; cyc.chkExp = 0;
            cyc.periodAndSince = (rebasePeriod << 16) | (rebasesSince & 0xFFFFu);
            ActiveCycle[pix] = cyc;
            keepAlive = true;
        }
    }

    if (stageIterLimit < maxIter)
    {
        COMPACT_GROUP_APPEND(keepAlive, pix, gi, s_groupCount, s_groupBase, OutActiveCount, OutActiveIndices)
    }
}
