//  Новый вершинный шейдер для генерации карты теней.
#version 450

//  Общая матрица пространства света из ShadowUBO.
layout(set = 0, binding = 0) uniform ShadowUBO {
    mat4 light_space_matrix;
} ubo;

//  Матрица модели текущего объекта (вращение пирамиды или неподвижный пол).
layout(push_constant) uniform PushConstants {
    mat4 model;
} pc;

//  Для записи глубины нужна только позиция вершины.
layout(location = 0) in vec3 inPos;

void main() {
    //  Преобразование из локального пространства в мировое, затем в пространство света.
    gl_Position = ubo.light_space_matrix * pc.model * vec4(inPos, 1.0);
}
