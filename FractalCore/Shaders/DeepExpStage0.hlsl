#include "PerturbDeepExpCommon.hlsli"

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    uint fastLim, expLim;
    LoadDeepLds(gi, fastLim, expLim);
    GroupMemoryBarrierWithGroupSync();

    uint py = tid.y + rowOffset;
    bool valid = (tid.x < width && py < height) &&
        !(tid.x >= skipX0 && tid.x < skipX1 && py >= skipY0 && py < skipY1);
    bool keepAlive = false;
    uint fullIdx = py * width + tid.x;

    if (valid)
    {
        float dmx = 0.0f, dmy = 0.0f;
        int dExp = -1073741824;
        uint m = 0u, iter = 0u;
        float chkMx = 2.0f, chkMy = 2.0f;
        int chkExp = -1073741823;
        uint rebasePeriod = 4u, rebasesSince = 0u;
        float res = -1.0f;
        bool done = StepDeepExp(ColCoordsExp[tid.x * 3u + 1u], RowCoordsExp[py * 3u + 1u], fastLim, expLim, stageIterLimit,
            dmx, dmy, dExp, m, iter, chkMx, chkMy, chkExp, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutIters[fullIdx] = res;
        }
        else
        {
            GpuPerturbState st;
            st.x = dmx; st.y = dmy; st.exp = dExp; st.m = m; st.iter = iter;
            ActiveState[fullIdx] = st;
            GpuPerturbCycleState cyc;
            cyc.chkX = chkMx; cyc.chkY = chkMy; cyc.chkExp = chkExp;
            cyc.periodAndSince = (rebasePeriod << 16) | (rebasesSince & 0xFFFFu);
            ActiveCycle[fullIdx] = cyc;
            keepAlive = true;
        }
    }

    COMPACT_GROUP_APPEND(keepAlive, fullIdx, gi, s_groupCount, s_groupBase, OutActiveCount, OutActiveIndices)
}
