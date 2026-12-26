// shaders/renderer/terrain.glsl — terrain layer blending (ADR-0024). The weight map says how much of
// each of four tiling layers a point shows; the layers are sampled in terrain-local metres.
// Include after "common/bindless.glsl" and "frame_data.glsl".
#ifndef AE_TERRAIN_GLSL
#define AE_TERRAIN_GLSL

vec4 ae_terrain_weights(GpuTerrain t, vec2 uv) {
    return textureLod(AE_TEX2D(t.weights_tex), uv * t.weight_uv.x + t.weight_uv.y, 0.0);
}

// The albedo of captures: the layers' average colours, no tiling detail.
vec3 ae_terrain_capture_albedo(GpuTerrain t, vec2 uv) {
    vec4 w = ae_terrain_weights(t, uv);
    w *= w;
    w /= max(w.x + w.y + w.z + w.w, 1e-4);
    return t.average[0].rgb * w.x + t.average[1].rgb * w.y + t.average[2].rgb * w.z + t.average[3].rgb * w.w;
}

#ifdef AE_TERRAIN
// One layer at `uv` (repeats). Far away a second, four times larger copy is mixed in, so that the
// repetition does not show. Explicit gradients: the callers branch per pixel.
vec3 ae_terrain_tap(GpuTerrain t, uint layer, vec2 uv, vec2 dx, vec2 dy, float dist) {
    float far = smoothstep(3.0, 12.0, dist * t.inv_tiling[layer]) * 0.65;
    vec3  c = vec3(0.0);
    if (far < 0.649) {
        c = textureGrad(AE_TEX2DARRAY(t.layers_tex), vec3(uv, float(layer)), dx, dy).rgb;
    }
    if (far > 0.001) {
        vec3 big = textureGrad(AE_TEX2DARRAY(t.layers_tex), vec3(uv.yx * 0.23 + 0.37, float(layer)), dx.yx * 0.23,
                               dy.yx * 0.23).rgb;
        c = far < 0.649 ? mix(c, big, far) : big;
    }
    return c;
}

// `local` = position relative to the terrain origin, `N` = geometric normal, `dist` = to the camera.
void ae_terrain_surface(GpuTerrain t, vec2 uv, vec3 local, vec3 N, float dist, out vec3 albedo, out float roughness) {
    vec3 dpx = dFdx(local);
    vec3 dpy = dFdy(local);
    // Ragged layer borders (the weight map is coarse) and large-scale brightness variation.
    vec4 noise = texture(AE_TEX2D(t.noise_tex), local.xz * (1.0 / 32.0));
    vec4 w = ae_terrain_weights(t, uv);
    w = w * w * max(vec4(0.05), 0.2 + 1.6 * noise);
    w /= max(w.x + w.y + w.z + w.w, 1e-4);

    albedo = vec3(0.0);
    roughness = 0.0;
    for (uint k = 0u; k < 4u; ++k) {
        if (w[k] < 0.004) {
            continue;
        }
        float s = t.inv_tiling[k];
        vec3  c;
        if (k == 1u && N.y < 0.85) { // steep rock: triplanar, a flat X/Z projection would smear
            vec3 b = N * N;
            b *= b;
            b /= b.x + b.y + b.z;
            c = ae_terrain_tap(t, k, local.xz * s, dpx.xz * s, dpy.xz * s, dist) * b.y +
                ae_terrain_tap(t, k, local.zy * s, dpx.zy * s, dpy.zy * s, dist) * b.x +
                ae_terrain_tap(t, k, local.xy * s, dpx.xy * s, dpy.xy * s, dist) * b.z;
        } else {
            c = ae_terrain_tap(t, k, local.xz * s, dpx.xz * s, dpy.xz * s, dist);
        }
        albedo += w[k] * c * t.tint[k].rgb;
        roughness += w[k] * t.tint[k].a;
    }
    float macro = 1.0 + 0.20 * (texture(AE_TEX2D(t.noise_tex), local.xz * (1.0 / 701.0)).r - 0.5) +
                  0.12 * (texture(AE_TEX2D(t.noise_tex), local.xz * (1.0 / 173.0) + 0.37).g - 0.5);
    // Close to the camera the layer textures are magnified: a finer octave of grain keeps them crisp.
    float near = 1.0 - smoothstep(6.0, 18.0, dist);
    if (near > 0.0) {
        float grain = textureGrad(AE_TEX2D(t.noise_tex), local.xz * (1.0 / 1.1), dpx.xz * (1.0 / 1.1),
                                  dpy.xz * (1.0 / 1.1)).b - 0.5;
        macro *= 1.0 + 0.22 * near * grain;
    }
    albedo = min(albedo * pow(macro, 2.2), vec3(1.0));
}
#endif // AE_TERRAIN

#endif // AE_TERRAIN_GLSL
