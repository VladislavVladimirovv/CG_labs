#include "graphics.hpp"
#include "graphics_internal.hpp"

#include <cstring>
#include <vector>
#include <iostream>

// ===== подключение glm =====
// В ЛР2 glm используется для векторного произведения (cross), нормализации
// (normalize) и удобной работы с vec3 при вычислении нормалей.
#include <glm/glm.hpp>

namespace graphics {

namespace {

// ===== содержимое Vertex =====
// В ЛР2 цвет больше не хранится в вершине (он вычисляется во фрагментном шейдере
// по модели Блинн-Фонга). Вместо него теперь нормаль, которая нужна для освещения.
// Размер вершины остался 24 байта — это важно, потому что в application.cpp
// vertex binding тоже использует stride = sizeof(float) * 6.
struct Vertex {
    float pos[3];
    float normal[3]; // Вместо цвета теперь нормаль
};

// ===== вспомогательная функция addTriangle =====
// Формула: normal = normalize(cross(p1 - p0, p2 - p0))
// Направление нормали (наружу/внутрь) зависит от порядка обхода p0→p1→p2.
// Если все нормали "вывернуты" и грань тёмная — достаточно поменять местами p1 и p2.
void addTriangle(std::vector<Vertex>& out, glm::vec3 p0, glm::vec3 p1, glm::vec3 p2) {
    glm::vec3 normal = glm::normalize(glm::cross(p1 - p0, p2 - p0));
    
    // Записываем 3 вершины, у каждой — позиция и одна и та же нормаль грани.
    // Это даёт плоское затенение (flat shading): у каждого треугольника своя нормаль.
    out.push_back({{p0.x, p0.y, p0.z}, {normal.x, normal.y, normal.z}});
    out.push_back({{p1.x, p1.y, p1.z}, {normal.x, normal.y, normal.z}});
    out.push_back({{p2.x, p2.y, p2.z}, {normal.x, normal.y, normal.z}});
}

} // namespace

Mesh createPyramidMesh() {
    glm::vec3 v0(-0.5f, -0.5f,  0.5f); // Основание
    glm::vec3 v1( 0.5f, -0.5f,  0.5f);
    glm::vec3 v2( 0.5f, -0.5f, -0.5f);
    glm::vec3 v3(-0.5f, -0.5f, -0.5f);
    glm::vec3 v4( 0.0f,  0.5f,  0.0f); // Пик

    std::vector<Vertex> vertices;
    vertices.reserve(18); // 6 треугольников по 3 вершины

    // ===== генерация граней через addTriangle =====
    // для каждой грани вызывается addTriangle, который сам считает нормаль.
    //
    // Порядок обхода вершин ВАЖЕН: он задаёт направление нормали наружу.
    // 4 боковые грани:
    addTriangle(vertices, v0, v1, v4); // Передняя
    addTriangle(vertices, v1, v2, v4); // Правая
    addTriangle(vertices, v2, v3, v4); // Задняя
    addTriangle(vertices, v3, v0, v4); // Левая

    // Основание (2 треугольника, нормаль смотрит вниз):
    // обход идёт в обратном направлении, чтобы normal указывал вниз, а не вверх.
    addTriangle(vertices, v0, v2, v1); 
    addTriangle(vertices, v0, v3, v2);

    const VkDeviceSize size = sizeof(Vertex) * vertices.size();

    VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    VmaAllocationCreateInfo alloc_info{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
               | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };

    Mesh mesh;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(graphics::internal::context.allocator, &buffer_info,
                        &alloc_info, &mesh.vertex_buffer,
                        &mesh.vertex_allocation, &info) != VK_SUCCESS) {
        std::cerr << "Failed to create pyramid vertex buffer\n";
        return {};
    }

    std::memcpy(info.pMappedData, vertices.data(), size);
    mesh.vertex_count = static_cast<uint32_t>(vertices.size());
    return mesh;
}

void destroyMesh(Mesh& mesh) {
    if (mesh.vertex_buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(graphics::internal::context.allocator,
                         mesh.vertex_buffer, mesh.vertex_allocation);
    }
    mesh = {};
}

} // namespace graphics