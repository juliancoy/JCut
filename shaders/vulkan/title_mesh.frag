#version 450
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vTexCoord;
layout(location = 2) in vec3 vBarycentric;
layout(location = 3) in vec3 vEdgeMask;
layout(location = 4) in float vSubjectDepth;
layout(location = 5) in float vSurfaceFacing;
layout(location = 6) in vec2 vSurfaceCoord;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D u_glyphAtlas;

layout(push_constant) uniform Push {
    mat4 u_mvp; vec4 u_uvRect; vec4 u_color; vec4 u_material; vec4 u_patternRect; vec4 u_extra; vec4 u_mesh;
} pc;

float boundaryCoverage() {
    vec3 edgeEnabled = step(vec3(0.5), vEdgeMask);
    if (dot(edgeEnabled, vec3(1.0)) <= 0.0) {
        return 1.0;
    }
    vec3 width = max(fwidth(vBarycentric) * 1.35, vec3(0.000001));
    vec3 smoothed = smoothstep(vec3(0.0), width, vBarycentric);
    vec3 selected = mix(vec3(1.0), smoothed, edgeEnabled);
    return clamp(min(selected.x, min(selected.y, selected.z)), 0.0, 1.0);
}

void main() {
    const vec3 light = normalize(vec3(-0.45, -0.35, 0.82));
    const vec3 view = vec3(0.0, 0.0, 1.0);
    const vec3 normal = normalize(vNormal);
    if (abs(pc.u_extra.z) > 0.5 && vSurfaceFacing * pc.u_extra.z <= 0.000001) {
        discard;
    }
    if ((pc.u_extra.w < -0.5 && vSubjectDepth >= -0.0001) ||
        (pc.u_extra.w > 0.5 && vSubjectDepth < -0.0001)) {
        discard;
    }
    const float diffuse = max(0.0, dot(normal, light));
    const float specular = pow(max(0.0, dot(normal, normalize(light + view))), 48.0);
    const float rim = pow(1.0 - max(0.0, dot(normal, view)), 3.0);
    const float warpBrightness = clamp(pc.u_extra.y, 0.25, 2.0);
    const bool surfaceBackgroundMaterial = pc.u_material.x < -9.5;
    const bool uniformSurfaceMesh = pc.u_material.x < -1.5;
    const float facing = clamp(abs(vSurfaceFacing), 0.0, 1.0);
    const float broadGrain = 0.5 + 0.5 * cos(vSurfaceCoord.x * 6.0);
    const float fineGrain = 0.5 + 0.5 * cos(vSurfaceCoord.x * 24.0);
    const float cylinderFinish =
        (0.80 + 0.20 * pow(facing, 0.65)) *
        (0.965 + broadGrain * 0.025 + fineGrain * 0.010);
    const float lighting = uniformSurfaceMesh
        ? warpBrightness * cylinderFinish
        : clamp((0.72 + diffuse * 0.36 + specular * 0.90 + rim * 0.12) *
                    warpBrightness,
                0.0,
                2.0);
    float meshCoverage = boundaryCoverage();

    int style = surfaceBackgroundMaterial
        ? int(round(-pc.u_material.x - 10.0))
        : int(pc.u_material.x + 0.5);
    if (pc.u_material.x < -0.5 && !surfaceBackgroundMaterial) {
        float alpha = pc.u_color.a * meshCoverage;
        outColor = vec4(pc.u_color.rgb * lighting * alpha, alpha);
        return;
    }

    vec4 sampleColor = texture(u_glyphAtlas, vTexCoord);
    float coverage = sampleColor.a;
    vec3 rgb = pc.u_color.rgb;
    float scale = max(pc.u_material.y, 0.1);
    vec2 p = gl_FragCoord.xy / max(scale, 0.1);
    if (style == 1) {
        float glow = smoothstep(0.02, 0.95, coverage);
        rgb = mix(rgb * 0.55, min(vec3(1.0), rgb * 1.85 + vec3(0.10, 0.18, 0.24)), glow);
    } else if (style == 2) {
        float stripe = step(0.48, fract((p.x + p.y) * 0.075));
        rgb = mix(rgb * 0.48, min(vec3(1.0), rgb * 1.25 + vec3(0.08)), stripe);
    } else if (style == 3) {
        vec2 grid = abs(fract(p * 0.075) - 0.5);
        float line = 1.0 - smoothstep(0.012, 0.040, min(grid.x, grid.y));
        rgb *= mix(0.94, 1.08, line);
    } else if (style == 4) {
        vec2 patternUv = pc.u_patternRect.xy + fract(p * 0.014) * pc.u_patternRect.zw;
        vec3 pattern = texture(u_glyphAtlas, patternUv).rgb;
        rgb = mix(rgb * 0.28, pattern, 0.82);
    } else if (style == 5) {
        float alpha = sampleColor.a * pc.u_color.a * meshCoverage;
        outColor = vec4(sampleColor.rgb * alpha, alpha);
        return;
    }
    float alpha = coverage * pc.u_color.a * meshCoverage;
    outColor = vec4(rgb * lighting * alpha, alpha);
}
