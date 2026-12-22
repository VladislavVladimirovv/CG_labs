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

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec3 fragNormal;

layout(location = 0) out vec4 outColor;

void main() {
    // 1. Ambient (рассеянный свет)
    vec3 ambient = pc.ambientColor * pc.materialAlbedo;

    // 2. Diffuse (основной свет)
    vec3 N = normalize(fragNormal);
    vec3 L = normalize(-pc.lightDir); // Направление от лампы к точке
    float diff = max(dot(N, L), 0.0);
    vec3 diffuse = diff * pc.lightColor * pc.materialAlbedo;

    // 3. Specular (Блинн-Фонг, блик)
    vec3 V = normalize(pc.cameraPos - fragPos);
    vec3 H = normalize(L + V);
    float spec = pow(max(dot(N, H), 0.0), pc.materialShininess);
    vec3 specular = spec * pc.lightColor * pc.materialSpecularColor;

    // Итоговый цвет
    vec3 finalColor = ambient + diffuse + specular;
    outColor = vec4(finalColor, 1.0);
}