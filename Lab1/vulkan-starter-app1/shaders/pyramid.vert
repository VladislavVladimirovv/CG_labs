#version 450

layout(push_constant) uniform Push {
    mat4 model;
    mat4 view;
    mat4 proj;
} pc;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inColor;

layout(location = 0) out vec3 fragColor;

void main() {
    gl_Position = pc.proj * pc.view * pc.model * vec4(inPos, 1.0);
    fragColor = inColor;
}