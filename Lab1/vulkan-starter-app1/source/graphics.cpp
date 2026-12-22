#include "graphics.hpp"            // объявления Mesh, createPyramidMesh, destroyMesh
#include "graphics_internal.hpp"   // даёт доступ к graphics::internal::context (VmaAllocator и т.д.)

#include <cstring>                 // std::memcpy
#include <vector>                  // std::vector
#include <iostream>                // std::cerr

namespace graphics {

// ============================================================================
// Анонимный namespace — служебные сущности видны только внутри этого файла.
// ============================================================================
namespace {

// Формат одной вершины: 3 float позиции + 3 float цвета = 24 байта.
// Именно этот layout описывается в VkVertexInputBindingDescription в application.cpp:
//   stride = sizeof(float) * 6, attribute 0 = pos (offset 0), attribute 1 = color (offset 12).
struct Vertex {
    float pos[3];
    float color[3];
};

} // namespace

// ============================================================================
// createPyramidMesh() — создаёт вершинный буфер с геометрией пирамиды.
//
// Шаги:
//   1) Задать 5 уникальных вершин (4 основания + вершина пирамиды).
//   2) Развернуть их по индексам в список из 18 вершин (по 3 на каждый треугольник).
//   3) Через VMA выделить GPU-буфер с флагами "хост-запись + mapped".
//   4) Скопировать данные в память через memcpy в pMappedData.
//   5) Вернуть структуру Mesh (VkBuffer + VmaAllocation + vertex_count).
// ============================================================================
Mesh createPyramidMesh() {
    // 4 вершины основания + вершина.
    // Позиции в локальных координатах, y — вверх.
    // Цвет задан на вершину, чтобы каждая грань получилась с градиентом.
    const std::vector<Vertex> vertices = {
        // Основание (y = -0.5)
        {{-0.5f, -0.5f,  0.5f}, {1, 0, 0}}, // красный
        {{ 0.5f, -0.5f,  0.5f}, {0, 1, 0}}, // зелёный
        {{ 0.5f, -0.5f, -0.5f}, {0, 0, 1}}, // синий
        {{-0.5f, -0.5f, -0.5f}, {1, 1, 0}}, // жёлтый
        // Пик (y = 0.5)
        {{ 0.0f,  0.5f,  0.0f}, {1, 1, 1}}, // белый
    };

    // 6 треугольников = 18 индексов.
    // Порядок обхода важен для нормалей (в ЛР2) и culling:
    //   * 4 боковые грани: (0,1,4), (1,2,4), (2,3,4), (3,0,4);
    //   * 2 треугольника основания: (0,2,1) и (0,3,2).
    // В ЛР1 culling отключён (CULL_MODE_NONE), поэтому порядок не критичен визуально,
    // но для ЛР2 он задаёт направление нормалей наружу.
    const uint32_t indices[18] = {
        0, 1, 4,
        1, 2, 4,
        2, 3, 4,
        3, 0, 4,
        0, 2, 1,
        0, 3, 2,
    };

    // "Разворачиваем" индексы в плоский список вершин (18 штук).
    // Это избавляет от необходимости создавать отдельный index buffer.
    std::vector<Vertex> ordered;
    ordered.reserve(18);
    for (uint32_t i : indices) ordered.push_back(vertices[i]);

    // Размер буфера в байтах = sizeof(Vertex) * 18 = 24 * 18 = 432 байта.
    const VkDeviceSize size = sizeof(Vertex) * ordered.size();

    // Описание VkBuffer: обычный вершинный буфер, эксклюзивный доступ.
    VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    // Через VMA выделяем "host-visible" память с автоматическим маппингом,
    // чтобы сразу писать в неё через memcpy без отдельного staging-буфера.
    VmaAllocationCreateInfo alloc_info{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
               | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };

    // Создаём буфер + аллокацию. pMappedData заполняется VMA автоматически,
    // потому что мы передали флаг VMA_ALLOCATION_CREATE_MAPPED_BIT.
    Mesh mesh;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(graphics::internal::context.allocator, &buffer_info,
                        &alloc_info, &mesh.vertex_buffer,
                        &mesh.vertex_allocation, &info) != VK_SUCCESS) {
        std::cerr << "Failed to create pyramid vertex buffer\n";
        return {};
    }

    // Копируем вершины в память GPU (в mapped-указатель).
    std::memcpy(info.pMappedData, ordered.data(), size);
    mesh.vertex_count = static_cast<uint32_t>(ordered.size()); // 18
    return mesh;
}

// ============================================================================
// destroyMesh() — освобождает буфер и аллокацию.
// Обязательно вызывать в shutdown(), иначе VMA в debug-сборке упадёт
// с assertion "Some allocations were not freed...".
// ============================================================================
void destroyMesh(Mesh& mesh) {
    if (mesh.vertex_buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(graphics::internal::context.allocator,
                         mesh.vertex_buffer, mesh.vertex_allocation);
    }
    mesh = {}; // обнуляем структуру, чтобы повторный вызов не делал double-free
}

} // namespace graphics