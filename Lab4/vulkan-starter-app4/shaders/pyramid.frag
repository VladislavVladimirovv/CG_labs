#version 450

layout(set = 0, binding = 0) uniform UBO {
    mat4 model;
    mat4 view;
    mat4 proj;
    vec3 cameraPos; float pad1;
    vec3 lightDir; float pad2;
    vec3 lightColor; float pad3;
    vec3 ambientColor; float pad4;
    vec3 materialSpecularColor; float materialShininess;
    //  Матрица вида и ортографической проекции источника света.
    mat4 light_space_matrix;
} ubo;

layout(set = 0, binding = 1) uniform sampler2D albedoTexture;
//  Карта глубины со сэмплером аппаратного сравнения.
layout(set = 0, binding = 2) uniform sampler2DShadow shadowMap;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec2 fragTexCoord;

layout(location = 0) out vec4 outColor;

void main() {
    vec3 texAlbedo = texture(albedoTexture, fragTexCoord).rgb;
    vec3 ambient = ubo.ambientColor * texAlbedo;

    vec3 N = normalize(fragNormal);
    vec3 L = normalize(-ubo.lightDir);
    float diff = max(dot(N, L), 0.0);
    vec3 diffuse = diff * ubo.lightColor * texAlbedo;

    vec3 V = normalize(ubo.cameraPos - fragPos);
    //  Блик вычисляется только на освещённой стороне; исключаем нормализацию нулевого вектора.
    vec3 halfVector = L + V;
    float spec = 0.0;
    if (diff > 0.0 && dot(halfVector, halfVector) > 0.000001) {
        vec3 H = normalize(halfVector);
        spec = pow(max(dot(N, H), 0.0), ubo.materialShininess);
    }
    vec3 specular = spec * ubo.lightColor * ubo.materialSpecularColor;

    //  Перевод мировой позиции фрагмента в пространство света.
    vec4 light_space_pos = ubo.light_space_matrix * vec4(fragPos, 1.0);
    vec3 proj_coords = light_space_pos.xyz / light_space_pos.w;
    //  Переход XY из [-1, 1] в UV [0, 1]; глубина Vulkan уже в [0, 1].
    proj_coords.xy = proj_coords.xy * 0.5 + 0.5;

    //  Небольшое смещение глубины при сравнении для уменьшения самозатенения.
    const float bias = 0.0001;
    //  LESS: 1 означает освещённость, 0 — тень; при фильтрации возможны промежуточные значения.
    float sampled_visibility = texture(
        shadowMap, vec3(proj_coords.xy, proj_coords.z - bias)
    );
    //  За пределами карты считаем фрагмент освещённым; выборка выполнена до условного выбора.
    bool inside = all(greaterThanEqual(proj_coords, vec3(0.0))) &&
                  all(lessThanEqual(proj_coords, vec3(1.0)));
    float visibility = inside ? sampled_visibility : 1.0;

    //  Тень ослабляет диффузный и зеркальный свет, не меняя фоновое освещение.
    vec3 finalColor = ambient + visibility * (diffuse + specular);
    outColor = vec4(finalColor, 1.0);
}
