// shaders/renderer/gi.glsl — irradiance probe volume sampling (ADR-0016).
// Probes sit on a regular grid (frame.gi_min + i / gi_inv_spacing). A surface blends its 8
// surrounding probes trilinearly, weighted DDGI-style by how much each probe lies in front of the
// surface (smooth back-face weight) and down-weighting probes that saw mostly back faces (they sit
// inside geometry). The sample point is pushed along the geometric normal to limit leaking.
#ifndef AE_GI_GLSL
#define AE_GI_GLSL

// Octahedral mapping of a unit vector to [-1, 1]^2 and back (CPU mirror: render_math.cpp).
vec2 ae_gi_oct_encode(vec3 d) {
    d /= abs(d.x) + abs(d.y) + abs(d.z);
    vec2 p = d.xy;
    if (d.z < 0.0) {
        p = (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
    }
    return p;
}

// Index of texel (x, y) of a probe's map; texels one step outside continue across the octahedron's
// edges (leaving one edge re-enters the same edge mirrored).
uint ae_gi_oct_texel(ivec2 t) {
    const int n = AE_GI_VIS_SIZE;
    if (t.x < 0 || t.x >= n) {
        t = ivec2(t.x < 0 ? 0 : n - 1, n - 1 - t.y);
    }
    if (t.y < 0 || t.y >= n) {
        t = ivec2(n - 1 - t.x, t.y < 0 ? 0 : n - 1);
    }
    return uint(t.y * n + t.x);
}

// Chebyshev upper bound on the chance that a surface `dist` away is seen, from the mean and mean
// squared distance the probe saw in that direction (cubed, as in DDGI, to sharpen it).
float ae_gi_chebyshev(vec2 moments, float dist, float min_variance) {
    if (dist <= moments.x) {
        return 1.0;
    }
    float variance = max(abs(moments.y - moments.x * moments.x), min_variance);
    float d = dist - moments.x;
    float p = variance / (variance + d * d);
    return p * p * p;
}

vec3 ae_gi_probe_irradiance(vec4 r, vec4 g, vec4 b, vec3 n) {
    return vec3(r.x + dot(r.yzw, n), g.x + dot(g.yzw, n), b.x + dot(b.yzw, n));
}

// Irradiance / pi at `pos` for shading normal `N` (geometric normal `Ng` for the offset).
// `V` points from the surface to the viewer (view bias of the visibility test).
// `weight` = 1 well inside the volume, fading to 0 over one probe cell outside it (and 0 while
// no surrounding probe has been captured yet): mix with the environment by it.
vec3 ae_gi_irradiance(FrameData frame, vec3 pos, vec3 N, vec3 Ng, vec3 V, out float weight) {
    weight = 0.0;
    if (frame.gi_counts.x < 2u) {
        return vec3(0.0); // no volume (gi_counts is zeroed when GI is off; no 64-bit compare)
    }
    uvec3 counts = frame.gi_counts;
    vec3  maxg = vec3(counts - 1u);
    vec3  g = (pos + Ng * frame.gi_normal_bias - frame.gi_min) * frame.gi_inv_spacing;
    vec3  outside = max(max(-g, g - maxg), vec3(0.0));
    float fade = clamp(1.0 - max(outside.x, max(outside.y, outside.z)), 0.0, 1.0);
    if (fade <= 0.0) {
        return vec3(0.0);
    }
    vec3  gc = clamp(g, vec3(0.0), maxg);
    uvec3 base = min(uvec3(gc), counts - 2u);
    vec3  f = gc - vec3(base);
    vec3  spacing = 1.0 / frame.gi_inv_spacing;
    vec3  sum = vec3(0.0);
    float wsum = 0.0;
    bool  visibility = frame.gi_visibility != 0u;
    float min_spacing = min(spacing.x, min(spacing.y, spacing.z));
    // Point tested against the probes' depth maps: off the surface along its normal and the view.
    vec3  q = pos + Ng * frame.gi_normal_bias + V * (0.6 * frame.gi_normal_bias);
    float max_dist = 1.5 * length(spacing);
    for (uint i = 0u; i < 8u; ++i) {
        uvec3 o = uvec3(i & 1u, (i >> 1) & 1u, (i >> 2) & 1u);
        uvec3 c = base + o;
        uint  index = c.x + counts.x * (c.y + counts.y * c.z);
        vec4  meta = frame.gi_probes.items[index].meta;
        if (meta.y <= 0.0) {
            continue; // not captured yet
        }
        vec3  tri = mix(1.0 - f, f, vec3(o));
        float w = 1.0;
        vec3  probe_pos = frame.gi_min + vec3(c) * spacing;
        float wrap = (dot(ae_safe_normalize(probe_pos - pos), Ng) + 1.0) * 0.5;
        w *= wrap * wrap + 0.2;
        if (meta.x > 0.2) {
            w *= 0.02; // inside geometry: only used when nothing better is around
        }
        if (visibility) {
            vec3  to_q = q - probe_pos;
            float dist = length(to_q);
            vec2  uv = ae_gi_oct_encode(to_q / max(dist, 1e-5)) * 0.5 + 0.5;
            vec2  t = uv * float(AE_GI_VIS_SIZE) - 0.5;
            ivec2 t0 = ivec2(floor(t));
            vec2  a = t - vec2(t0);
            vec2  m = mix(mix(frame.gi_probes.items[index].vis[ae_gi_oct_texel(t0)],
                              frame.gi_probes.items[index].vis[ae_gi_oct_texel(t0 + ivec2(1, 0))], a.x),
                          mix(frame.gi_probes.items[index].vis[ae_gi_oct_texel(t0 + ivec2(0, 1))],
                              frame.gi_probes.items[index].vis[ae_gi_oct_texel(t0 + ivec2(1, 1))], a.x), a.y);
            w *= max(ae_gi_chebyshev(m, min(dist, max_dist), 1e-3 * min_spacing * min_spacing), 1e-4);
            if (w < 0.2) {
                w *= w * w * 25.0; // crush what is barely visible
            }
        }
        w = max(w * tri.x * tri.y * tri.z, visibility ? 1e-12 : 1e-6);
        sum += ae_gi_probe_irradiance(frame.gi_probes.items[index].r, frame.gi_probes.items[index].g,
                                      frame.gi_probes.items[index].b, N) * w;
        wsum += w;
    }
    if (wsum <= 0.0) {
        return vec3(0.0);
    }
    weight = fade;
    return max(sum / wsum, vec3(0.0)) * frame.gi_intensity;
}

#endif
