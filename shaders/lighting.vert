#version 450
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in float triangle;
layout(location = 3) in vec2 uv;
layout(location = 3) out vec2 textureUV;
layout(location = 2) flat out float triangleFace;
layout(location = 0) out vec3 worldPosition;
layout(location = 1) out vec3 worldNormal;
layout(set = 0, binding = 0, std140) uniform Scene {
    mat4 model;
    vec4 cameraPosition;
    vec4 cameraRight;
    vec4 cameraUp;
    vec4 cameraForward;
    vec4 projection; // tan(fov/2), aspect, near, far
    vec4 lightDirection; // direction in which light travels
    vec4 lightColor; // rgb, intensity
    vec4 ambient; // rgb, intensity
    vec4 albedo;
    vec4 specular; // rgb, shininess
    vec4 options; // perspective, zoom, face colors, wireframe
} scene;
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
