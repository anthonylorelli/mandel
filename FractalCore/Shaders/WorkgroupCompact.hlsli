#ifndef FRACTAL_WORKGROUP_COMPACT_HLSLI
#define FRACTAL_WORKGROUP_COMPACT_HLSLI

// Decodes a linear pixel index and 2x2 subpixel corner (0..3) into pixel coordinates
// and 3-slot subpixel coordinate table offsets (kx, ky in {0, 2}).
void DecodeSubpixelCorner(
    uint pix, uint corner, uint imgWidth,
    out uint px, out uint py, out uint kx, out uint ky)
{
    py = pix / imgWidth;
    px = pix - py * imgWidth;
    kx = (corner & 1u) ? 2u : 0u;
    ky = (corner & 2u) ? 2u : 0u;
}

// Two-level workgroup stream compaction into a global active-index UAV buffer.
// Implemented as a macro so FXC cs_5_0 validates groupshared/UAV InterlockedAdd targets directly.
#define COMPACT_GROUP_APPEND(keepAliveExpr, itemIndexExpr, groupIndexExpr, groupCountVar, groupBaseVar, globalCountUav, globalIndicesUav) \
    { \
        uint _compactLocalOffset = 0u; \
        if (keepAliveExpr) \
        { \
            InterlockedAdd(groupCountVar, 1u, _compactLocalOffset); \
        } \
        GroupMemoryBarrierWithGroupSync(); \
        if ((groupIndexExpr) == 0u && (groupCountVar) > 0u) \
        { \
            InterlockedAdd(globalCountUav[0], groupCountVar, groupBaseVar); \
        } \
        GroupMemoryBarrierWithGroupSync(); \
        if (keepAliveExpr) \
        { \
            globalIndicesUav[groupBaseVar + _compactLocalOffset] = (itemIndexExpr); \
        } \
    }

#endif // FRACTAL_WORKGROUP_COMPACT_HLSLI
