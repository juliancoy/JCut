#version 450
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec3 inBarycentric;
layout(location = 4) in vec3 inEdgeMask;
layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vTexCoord;
layout(location = 2) out vec3 vBarycentric;
layout(location = 3) out vec3 vEdgeMask;
layout(location = 4) out float vSubjectDepth;
layout(location = 5) out float vSurfaceFacing;
layout(location = 6) out vec2 vSurfaceCoord;
layout(push_constant) uniform Push {
    mat4 u_mvp; vec4 u_uvRect; vec4 u_color; vec4 u_material; vec4 u_patternRect; vec4 u_extra; vec4 u_mesh;
} pc;

vec3 warpPoint(vec3 point,
               int surfaceMode,
               bool normalizedFullCylinder,
               float phase,
               float radius,
               float amount) {
    if (surfaceMode == 1) {
        float theta = (normalizedFullCylinder ? point.x : (point.x / radius) * amount) + phase;
        float localRadius = radius + point.z;
        return vec3(sin(theta) * localRadius,
                    point.y * abs(amount),
                    cos(theta) * localRadius - radius);
    }
    if (surfaceMode == 2) {
        float theta = (normalizedFullCylinder ? point.y : (point.y / radius) * amount) + phase;
        float localRadius = radius + point.z;
        return vec3(point.x * abs(amount),
                    sin(theta) * localRadius,
                    cos(theta) * localRadius - radius);
    }
    if (surfaceMode == 3) {
        float theta = (point.x / radius) * amount + phase;
        float c = cos(theta), s = sin(theta);
        return vec3(point.x, point.y * c - point.z * s, point.y * s + point.z * c);
    }
    if (surfaceMode == 4) {
        float normalizedX = point.x / radius;
        return vec3(point.x, point.y, point.z + amount * normalizedX * normalizedX * radius);
    }
    return point;
}

void main() {
    float phase = pc.u_mesh.x;
    int surfaceMode = int(pc.u_mesh.z + 0.5);
    bool normalizedFullCylinder = surfaceMode >= 10;
    if (normalizedFullCylinder) {
        surfaceMode -= 10;
    }
    float radius = max(0.05, abs(pc.u_mesh.y));
    float amount = pc.u_mesh.w;
    vec3 position = warpPoint(inPosition, surfaceMode, normalizedFullCylinder,
                              phase, radius, amount);
    vec3 normalTip = warpPoint(inPosition + normalize(inNormal) * 0.02,
                               surfaceMode, normalizedFullCylinder,
                               phase, radius, amount);
    vec3 surfaceNormal = normalize(normalTip - position);
    vec3 facingTip = warpPoint(inPosition + vec3(0.0, 0.0, 0.02),
                               surfaceMode, normalizedFullCylinder,
                               phase, radius, amount);
    vec3 facingNormal = normalize(facingTip - position);
    gl_Position = pc.u_mvp * vec4(position, 1.0);
    vSubjectDepth = 5.2 - gl_Position.w;
    float cy = cos(pc.u_material.z), sy = sin(pc.u_material.z);
    float cx = cos(pc.u_material.w), sx = sin(pc.u_material.w);
    float cz = cos(pc.u_extra.x), sz = sin(pc.u_extra.x);
    vec3 normal = vec3(cy * surfaceNormal.x + sy * surfaceNormal.z,
                       surfaceNormal.y,
                       -sy * surfaceNormal.x + cy * surfaceNormal.z);
    normal = vec3(normal.x, cx * normal.y - sx * normal.z, sx * normal.y + cx * normal.z);
    vNormal = normalize(vec3(cz * normal.x - sz * normal.y,
                             sz * normal.x + cz * normal.y,
                             normal.z));
    facingNormal = vec3(cy * facingNormal.x + sy * facingNormal.z,
                        facingNormal.y,
                        -sy * facingNormal.x + cy * facingNormal.z);
    facingNormal = vec3(facingNormal.x,
                        cx * facingNormal.y - sx * facingNormal.z,
                        sx * facingNormal.y + cx * facingNormal.z);
    vSurfaceFacing = normalize(vec3(cz * facingNormal.x - sz * facingNormal.y,
                                    sz * facingNormal.x + cz * facingNormal.y,
                                    facingNormal.z)).z;
    vSurfaceCoord = inPosition.xy;
    vTexCoord = pc.u_uvRect.xy + (inUv * pc.u_uvRect.zw);
    vBarycentric = inBarycentric;
    vEdgeMask = inEdgeMask;
}
