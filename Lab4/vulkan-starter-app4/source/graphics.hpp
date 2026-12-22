#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>
#include <vk_mem_alloc.h>

namespace graphics {

struct Mesh {
    VkBuffer vertex_buffer = VK_NULL_HANDLE;
    VmaAllocation vertex_allocation = VK_NULL_HANDLE;
    VkBuffer index_buffer = VK_NULL_HANDLE;
    VmaAllocation index_allocation = VK_NULL_HANDLE;
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;
};

struct Texture {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

//  Ресурсы карты теней: изображение глубины, память, представление, сэмплер сравнения и размер.
struct ShadowMap {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t width = 2048;
    uint32_t height = 2048;
};

Mesh createPyramidMesh();
void destroyMesh(Mesh& mesh);

//  Создание геометрии пола, на который падает тень.
Mesh createFloorMesh();

Texture createTexture(const char* path);
void destroyTexture(Texture& texture);

//  Создание и освобождение карты теней.
ShadowMap createShadowMap(uint32_t width, uint32_t height);
void destroyShadowMap(ShadowMap& shadow_map);

}
