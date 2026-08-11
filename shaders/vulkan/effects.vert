#version 450
layout(location = 0) out vec2 v_texCoord;
layout(set = 0, binding = 4) uniform FrameUniforms {
    vec4 outputSizeAndInverse;
    vec4 backgroundShadows;
    vec4 backgroundMidtones;
    vec4 backgroundHighlights;
    vec4 backgroundGrade;
    vec4 effectParams;
    vec4 effectDomain;
    vec4 effectMaskDomain;
    vec4 surfaceWarp;
    vec4 surfaceGrid;
} frame;
layout(push_constant) uniform Push {
    mat4 u_mvp;
    float u_brightness;
    float u_contrast;
    float u_saturation;
    float u_opacity;
    vec4 u_shadows;
    vec4 u_midtones;
    vec4 u_highlights;
} pc;
void main() {
    vec2 pos;
    vec2 uv;
    int mode = int(round(frame.surfaceWarp.x));
    if (mode == 0) {
        if (gl_VertexIndex == 0) pos = vec2(-1.0, -1.0);
        else if (gl_VertexIndex == 1) pos = vec2(1.0, -1.0);
        else if (gl_VertexIndex == 2) pos = vec2(-1.0, 1.0);
        else pos = vec2(1.0, 1.0);
        uv = vec2(pos.x * 0.5 + 0.5, pos.y * 0.5 + 0.5);
    } else {
        int segments = int(clamp(round(frame.surfaceGrid.x), 2.0, 96.0));
        int vertexInCell = gl_VertexIndex % 6;
        int cell = gl_VertexIndex / 6;
        int x = cell % segments;
        int y = cell / segments;
        int dx = (vertexInCell == 1 || vertexInCell == 3 || vertexInCell == 5) ? 1 : 0;
        int dy = (vertexInCell == 2 || vertexInCell == 4 || vertexInCell == 5) ? 1 : 0;
        uv = vec2(float(x + dx), float(y + dy)) / float(segments);
        pos = vec2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
    }
    vec3 surfacePos = vec3(pos, 0.0);
    if (mode != 0) {
        float amount = frame.surfaceWarp.y;
        float radius = max(abs(frame.surfaceWarp.z), 0.05);
        float phase = frame.surfaceWarp.w;
        if (mode == 1) {
            float theta = (surfacePos.x / radius) * amount + phase;
            surfacePos = vec3(sin(theta) * radius,
                              surfacePos.y,
                              surfacePos.z + (cos(theta) - 1.0) * radius);
        } else if (mode == 2) {
            float theta = (surfacePos.y / radius) * amount + phase;
            surfacePos = vec3(surfacePos.x,
                              sin(theta) * radius,
                              surfacePos.z + (cos(theta) - 1.0) * radius);
        } else if (mode == 3) {
            float theta = (surfacePos.x / radius) * amount + phase;
            float c = cos(theta);
            float s = sin(theta);
            surfacePos = vec3(surfacePos.x,
                              surfacePos.y * c - surfacePos.z * s,
                              surfacePos.y * s + surfacePos.z * c);
        } else if (mode == 4) {
            float nx = surfacePos.x / radius;
            surfacePos.z += amount * nx * nx * radius;
        }
    }
    v_texCoord = uv;
    gl_Position = pc.u_mvp * vec4(surfacePos, 1.0);
}
