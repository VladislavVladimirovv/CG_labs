#version 450

layout(push_constant) uniform Push {
    mat4 model;
    mat4 view;
    mat4 proj;
    vec3 cameraPos; float pad1;
    vec3 lightDir; float pad2;
    vec3 lightColor; float pad3;
    vec3 ambientColor; float pad4;
    vec3 materialAlbedo; float materialShininess;
    vec3 materialSpecularColor; float pad5;
} pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec3 fragNormal;

void main() {
    vec4 worldPos = pc.model * vec4(inPos, 1.0);
    fragPos = worldPos.xyz;
    fragNormal = mat3(transpose(inverse(pc.model))) * inNormal;
    gl_Position = pc.proj * pc.view * worldPos;
}