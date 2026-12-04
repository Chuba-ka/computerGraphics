#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene.glsl"
layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 0) out vec4 color;
layout(location = 3) in vec2 textureUV;
layout(set = 0, binding = 1) uniform sampler2D albedoTexture;
layout(location = 2) flat in float triangleFace;
layout(set = 0, binding = 2) uniform sampler2DShadow shadowMap;

float lightVisibility(vec3 position) {
    vec3 projected = (scene.lightViewProjection * vec4(position, 1.0)).xyz;
    vec2 uv = projected.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))) ||
        projected.z < 0.0 || projected.z >= 1.0) {
        return 1.0;
    }
    return texture(shadowMap, vec3(uv, projected.z));
}

void main() {
    if (scene.options.w > 0.5) {
        color = vec4(180.0/255.0, 220.0/255.0, 1.0, 1.0);
        return;
    }
    vec3 baseColor = scene.albedo.w > 0.5 ? texture(albedoTexture, textureUV).rgb : scene.albedo.rgb;
    if (scene.albedo.w < 0.5 && scene.options.z > 0.5) {
        baseColor *= triangleFace > 0.5 ? vec3(245, 170, 75)/255.0 : vec3(75, 170, 235)/255.0;
    }
    vec3 N = normalize(worldNormal);
    vec3 L = normalize(-scene.lightDirection.xyz);
    vec3 delta = scene.options.x > 0.5 ? scene.cameraPosition.xyz - worldPosition
                                           : -scene.cameraForward.xyz;
    vec3 V = delta / max(length(delta), 0.00001);
    vec3 halfVector = L + V;
    vec3 H = halfVector / max(length(halfVector), 0.00001);
    float diffuse = max(dot(N, L), 0.0);
    float highlight = diffuse > 0.0 ? pow(max(dot(N, H), 0.0), scene.specular.w) : 0.0;
    vec3 result = scene.ambient.rgb * scene.ambient.w * baseColor
                + lightVisibility(worldPosition) * scene.lightColor.rgb * scene.lightColor.w *
                  (baseColor * diffuse + scene.specular.rgb * highlight);
    color = vec4(result, 1.0);
}
