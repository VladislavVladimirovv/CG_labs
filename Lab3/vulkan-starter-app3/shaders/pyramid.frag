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

// добавлен сэмплер для текстуры (set=0, binding=1)
layout(set = 0, binding = 1) uniform sampler2D albedoTexture;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec2 fragTexCoord; // из вершинного шейдера

layout(location = 0) out vec4 outColor;

void main() {
    // альбедо теперь берётся из текстуры, а не из константы
    vec3 texAlbedo = texture(albedoTexture, fragTexCoord).rgb;

    vec3 ambient = ubo.ambientColor * texAlbedo;

    vec3 N = normalize(fragNormal);
    vec3 L = normalize(-ubo.lightDir);
    float diff = max(dot(N, L), 0.0);
    vec3 diffuse = diff * ubo.lightColor * texAlbedo; // diffuse на основе текстуры

    vec3 V = normalize(ubo.cameraPos - fragPos);
    vec3 H = normalize(L + V);
    float spec = pow(max(dot(N, H), 0.0), ubo.materialShininess);
    vec3 specular = spec * ubo.lightColor * ubo.materialSpecularColor;

    vec3 finalColor = ambient + diffuse + specular;
    outColor = vec4(finalColor, 1.0);
}