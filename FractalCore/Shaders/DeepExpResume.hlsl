#include "PerturbDeepExpCommon.hlsli"

[numthreads(256, 1, 1)]
void main(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    uint fastLim, expLim;
    LoadDeepLds(gi, fastLim, expLim);
    GroupMemoryBarrierWithGroupSync();

    uint activeTotal = SubpixelCountSrv[0];
    uint activeIdx = (gid.y * 32768u + gid.x) * 256u + gi;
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
        float dmx = st.x, dmy = st.y;
        int dExp = st.exp;
        uint m = st.m, iter = st.iter;
        float chkMx = cyc.chkX, chkMy = cyc.chkY;
        int chkExp = cyc.chkExp;
        uint rebasePeriod = max(4u, cyc.periodAndSince >> 16);
        uint rebasesSince = cyc.periodAndSince & 0xFFFFu;
        float res = -1.0f;
        bool done = StepDeepExp(ColCoordsExp[px * 3u + 1u], RowCoordsExp[py * 3u + 1u], fastLim, expLim, stageIterLimit,
            dmx, dmy, dExp, m, iter, chkMx, chkMy, chkExp, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutIters[pix] = res;
        }
        else
        {
            st.x = dmx; st.y = dmy; st.exp = dExp; st.m = m; st.iter = iter;
            ActiveState[pix] = st;
            cyc.chkX = chkMx; cyc.chkY = chkMy; cyc.chkExp = chkExp;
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
