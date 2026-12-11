#include "PerturbLdsBlaCommon.hlsli"

[numthreads(32, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    if (gi == 0u) s_groupCount = 0u;
    uint sharedLim = LoadLdsOrbit512(gi);
    GroupMemoryBarrierWithGroupSync();

    uint py = tid.y + rowOffset;
    bool valid = (tid.x < width && py < height) &&
        !(tid.x >= skipX0 && tid.x < skipX1 && py >= skipY0 && py < skipY1);
    bool keepAlive = false;
    uint fullIdx = py * width + tid.x;

    if (valid)
    {
        float dx = 0.0f, dy = 0.0f;
        uint m = 0u, iter = 0u;
        float chkDx = 1e30f, chkDy = 1e30f;
        uint rebasePeriod = 4u, rebasesSince = 0u;
        float res = -1.0f;
        bool done = StepPerturbLdsBla(ColCoords[tid.x * 3u + 1u], RowCoords[py * 3u + 1u], sharedLim, stageIterLimit,
            dx, dy, m, iter, chkDx, chkDy, rebasePeriod, rebasesSince, res);
        if (done)
        {
            OutIters[fullIdx] = res;
        }
        else
        {
            GpuPerturbState st;
            st.x = dx; st.y = dy; st.exp = 0; st.m = m; st.iter = iter;
            ActiveState[fullIdx] = st;
            GpuPerturbCycleState cyc;
            cyc.chkX = chkDx; cyc.chkY = chkDy; cyc.chkExp = 0;
            cyc.periodAndSince = (rebasePeriod << 16) | (rebasesSince & 0xFFFFu);
            ActiveCycle[fullIdx] = cyc;
            keepAlive = true;
        }
    }

    COMPACT_GROUP_APPEND(keepAlive, fullIdx, gi, s_groupCount, s_groupBase, OutActiveCount, OutActiveIndices)
}
