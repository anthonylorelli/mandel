#include "ShallowCommon.hlsli"

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    uint py = tid.y + rowOffset;
    if (tid.x >= width || py >= height) return;
    if (tid.x >= skipX0 && tid.x < skipX1 && py >= skipY0 && py < skipY1) return;
    float xc = ColCoords[tid.x * 3u + 1u];
    float yc = RowCoords[py * 3u + 1u];
    OutIters[(tid.y + outRowOffset) * width + tid.x] = EvalShallowSample(xc, yc);
}
