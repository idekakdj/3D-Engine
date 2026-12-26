// shaders/renderer/lod.glsl — level-of-detail selection, mirrors engine/renderer/src/lod.h.
// Include after "cull_data.glsl".
#ifndef AE_LOD_GLSL
#define AE_LOD_GLSL

#define AE_LOD_HYSTERESIS 0.8

// previous < 0: no history.
uint ae_select_lod(LodTableRef t, float scale, float dist, float k, int previous) {
    if (!(k > 0.0)) {
        return 0u;
    }
    float per_unit = scale * k;
    uint  level = 0u;
    uint  strict_level = 0u;
    uint  count = min(t.count, AE_MAX_LODS);
    for (uint i = 1u; i < count; ++i) {
        float e = t.error[i] * per_unit;
        if (e <= dist) {
            level = i;
        }
        if (e <= dist * AE_LOD_HYSTERESIS) {
            strict_level = i;
        }
    }
    if (previous >= 0 && level > uint(previous)) {
        level = max(uint(previous), strict_level);
    }
    return level;
}

#endif
