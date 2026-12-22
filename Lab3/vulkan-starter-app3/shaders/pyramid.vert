#version 450

// PushConstants заменены на UBO (set=0, binding=0)
layout(set = 0, binding = 0) uniform UBO {
    mat4 model;
    mat4 view;
    mat4 proj;
    vec3 cameraPos; float pad1;
    vec3 lightDir; float pad2;
    vec3 lightColor; float pad3;
    vec3 ambientColor; float pad4;
    vec3 materialSpecularColor; float materialShininess; // materialAlbedo убран
} ubo;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord; // добавлен атрибут текстурных координат

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec2 fragTexCoord; // передача UV во фрагментный шейдер

void main() {
    vec4 worldPos = ubo.model * vec4(inPos, 1.0);
    fragPos = worldPos.xyz;
    fragNormal = mat3(transpose(inverse(ubo.model))) * inNormal;
    fragTexCoord = inTexCoord; // проброс UV
    gl_Position = ubo.proj * ubo.view * worldPos;
}