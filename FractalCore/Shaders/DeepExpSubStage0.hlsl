#include "PerturbDeepExpCommon.hlsli"

[numthreads(256, 1, 1)]
void main(uint3 gid : SV_GroupID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    uint fastLim, expLim;
    LoadDeepLds(gi, fastLim, expLim);
    GroupMemoryBarrierWithGroupSync();

    uint totalRays = SubpixelCountSrv[0] * 4u;
    uint rem = (totalRays > subRayOffset) ? (totalRays - subRayOffset) : 0u;
    uint batchRays = (subpixelTotal == 0xFFFFFFFFu) ? rem : min(rem, subpixelTotal);
    uint localIdx = (gid.y * 32768u + gid.x) * 256u + gi;
    bool valid = (localIdx < batchRays);
    bool keepAlive = false;
    uint sIdx = subRayOffset + localIdx;

    if (valid)
    {
        uint pix = SubpixelIndices[sIdx >> 2];
        uint px, py, kx, ky;
        DecodeSubpixelCorner(pix, sIdx & 3u, width, px, py, kx, ky);
        float dmx = 0.0f, dmy = 0.0f;
        int dExp = -1073741824;
        uint m = 0u, iter = 0u;
        float chkMx = 2.0f, chkMy = 2.0f;
        int chkExp = -1073741823;
        uint rebasePeriod = 4u, rebasesSince = 0u;
        float res = -1.0f;
        bool done = StepDeepExp(ColCoordsExp[px * 3u + kx], RowCoordsExp[py * 3u + ky], fastLim, expLim, stageIterLimit,
            dmx, dmy, dExp, m, iter, chkMx, chkMy, chkExp, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutSubpixelsFlat[sIdx] = res;
        }
        else
        {
            GpuPerturbState st;
            st.x = dmx; st.y = dmy; st.exp = dExp; st.m = m; st.iter = iter;
            ActiveState[localIdx] = st;
            GpuPerturbCycleState cyc;
            cyc.chkX = chkMx; cyc.chkY = chkMy; cyc.chkExp = chkExp;
            cyc.periodAndSince = (rebasePeriod << 16) | (rebasesSince & 0xFFFFu);
            ActiveCycle[localIdx] = cyc;
            keepAlive = true;
        }
    }

    COMPACT_GROUP_APPEND(keepAlive, sIdx, gi, s_groupCount, s_groupBase, OutActiveCount, OutActiveIndices)
}
