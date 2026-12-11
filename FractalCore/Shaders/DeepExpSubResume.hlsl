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
        float dmx = st.x, dmy = st.y;
        int dExp = st.exp;
        uint m = st.m, iter = st.iter;
        float chkMx = cyc.chkX, chkMy = cyc.chkY;
        int chkExp = cyc.chkExp;
        uint rebasePeriod = max(4u, cyc.periodAndSince >> 16);
        uint rebasesSince = cyc.periodAndSince & 0xFFFFu;
        float res = -1.0f;
        bool done = StepDeepExp(ColCoordsExp[px * 3u + kx], RowCoordsExp[py * 3u + ky], fastLim, expLim, stageIterLimit,
            dmx, dmy, dExp, m, iter, chkMx, chkMy, chkExp, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutSubpixelsFlat[sIdx] = res;
        }
        else
        {
            st.x = dmx; st.y = dmy; st.exp = dExp; st.m = m; st.iter = iter;
            ActiveState[localIdx] = st;
            cyc.chkX = chkMx; cyc.chkY = chkMy; cyc.chkExp = chkExp;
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
