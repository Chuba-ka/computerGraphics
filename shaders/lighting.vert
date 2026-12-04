#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in float triangle;
layout(location = 3) in vec2 uv;
layout(location = 3) out vec2 textureUV;
layout(location = 2) flat out float triangleFace;
layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
void main() {
    textureUV = uv;
    triangleFace = triangle;
    worldPosition = (scene.model * vec4(position, 1)).xyz;
    worldNormal = mat3(scene.model) * normal;
    vec3 offset = worldPosition - scene.cameraPosition.xyz;
    float z = dot(offset, scene.cameraForward.xyz);
    float n = scene.projection.z, f = scene.projection.w;
    float scale = scene.projection.x / scene.options.y;
    gl_Position = vec4(dot(offset, scene.cameraRight.xyz) / (scale * scene.projection.y),
                       -dot(offset, scene.cameraUp.xyz) / scale,
                       f / (f - n) * z - f * n / (f - n), z);
    if (scene.options.x < 0.5) {
        // Match perspective size at the initial camera distance of four units.
        gl_Position = vec4(gl_Position.xy / 4.0, (z - n) / (f - n), 1.0);
    }
}
