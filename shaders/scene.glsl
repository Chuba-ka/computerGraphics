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
    mat4 lightViewProjection;
} scene;
