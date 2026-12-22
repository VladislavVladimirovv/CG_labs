#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>
#include <vk_mem_alloc.h>

namespace graphics {

struct Mesh {
    VkBuffer vertex_buffer = VK_NULL_HANDLE;
    VmaAllocation vertex_allocation = VK_NULL_HANDLE;
    uint32_t vertex_count = 0;
};

Mesh createPyramidMesh();
void destroyMesh(Mesh& mesh);

} // namespace graphics