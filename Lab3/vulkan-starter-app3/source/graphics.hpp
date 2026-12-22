#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>
#include <vk_mem_alloc.h>

namespace graphics {

// ЛР3: в Mesh добавлены поля для индексного буфера
struct Mesh {
    VkBuffer vertex_buffer = VK_NULL_HANDLE;
    VmaAllocation vertex_allocation = VK_NULL_HANDLE;
    VkBuffer index_buffer = VK_NULL_HANDLE;          // ЛР3: индексный буфер
    VmaAllocation index_allocation = VK_NULL_HANDLE; // ЛР3: аллокация индексов
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;                        // ЛР3: количество индексов
};

// ЛР3: добавлена структура Texture
struct Texture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

Mesh createPyramidMesh();
void destroyMesh(Mesh& mesh);

// ЛР3: добавлены функции для работы с текстурой
Texture createTexture(const char* path);
void destroyTexture(Texture& texture);

} // namespace graphics