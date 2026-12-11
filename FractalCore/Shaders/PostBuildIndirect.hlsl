#include "MoviePostCommon.hlsli"

Buffer<uint> InSubCounter : register(t5);
RWBuffer<uint> OutIndirectArgs : register(u0);

[numthreads(1, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint totalRays = InSubCounter[0] * 4u;
    uint rem = (totalRays > subRayOffset) ? (totalRays - subRayOffset) : 0u;
    uint subTotal = (subRayLimit > 0u) ? min(rem, subRayLimit) : rem;
    uint groups = (subTotal > 0u) ? ((subTotal + subGroupThreads - 1u) / subGroupThreads) : 0u;
    OutIndirectArgs[0] = (groups > 32768u) ? 32768u : groups;
    OutIndirectArgs[1] = (groups > 32768u) ? ((groups + 32767u) / 32768u) : 1u;
    OutIndirectArgs[2] = 1u;
}
