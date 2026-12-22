#include "graphics.hpp"
#include "graphics_internal.hpp"

#include <cstring>
#include <vector>
#include <iostream>

#include <glm/glm.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

namespace graphics {

namespace {

struct Vertex {
    float pos[3];
    float normal[3];
    float texCoord[2];
};

void addTriangle(std::vector<Vertex>& out,
                 glm::vec3 p0, glm::vec3 p1, glm::vec3 p2,
                 glm::vec2 uv0, glm::vec2 uv1, glm::vec2 uv2) {
    glm::vec3 normal = glm::normalize(glm::cross(p1 - p0, p2 - p0));
    out.push_back({{p0.x, p0.y, p0.z}, {normal.x, normal.y, normal.z}, {uv0.x, uv0.y}});
    out.push_back({{p1.x, p1.y, p1.z}, {normal.x, normal.y, normal.z}, {uv1.x, uv1.y}});
    out.push_back({{p2.x, p2.y, p2.z}, {normal.x, normal.y, normal.z}, {uv2.x, uv2.y}});
}

VkCommandPool getTempCommandPool() {
    static VkCommandPool pool = VK_NULL_HANDLE;
    if (pool == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo ci{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = graphics::internal::context.graphics_queue_index,
        };
        if (vkCreateCommandPool(graphics::internal::context.device, &ci, nullptr, &pool) != VK_SUCCESS) {
            std::cerr << "Failed to create temporary command pool\n";
        }
    }
    return pool;
}

VkCommandBuffer beginSingleTimeCommands() {
    VkCommandBufferAllocateInfo alloc{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = getTempCommandPool(),
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(graphics::internal::context.device, &alloc, &cmd);

    VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(cmd, &begin);
    return cmd;
}

void endSingleTimeCommands(VkCommandBuffer cmd) {
    auto& ctx = graphics::internal::context;
    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    vkQueueSubmit(ctx.graphics_queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(ctx.graphics_queue);

    vkFreeCommandBuffers(ctx.device, getTempCommandPool(), 1, &cmd);
}

void createBufferWithStaging(VkDeviceSize size,
                             VkBufferUsageFlags usage,
                             const void* data,
                             VkBuffer& out_buffer,
                             VmaAllocation& out_allocation) {
    auto& ctx = graphics::internal::context;

    VkBufferCreateInfo staging_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationCreateInfo staging_alloc{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
               | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    VkBuffer staging_buffer = VK_NULL_HANDLE;
    VmaAllocation staging_allocation = VK_NULL_HANDLE;
    VmaAllocationInfo staging_info_mapped{};
    if (vmaCreateBuffer(ctx.allocator, &staging_info, &staging_alloc,
                        &staging_buffer, &staging_allocation, &staging_info_mapped) != VK_SUCCESS) {
        std::cerr << "Failed to create staging buffer\n";
        return;
    }
    std::memcpy(staging_info_mapped.pMappedData, data, size);
    //  Сброс CPU-записи staging-буфера перед копированием геометрии на GPU.
    vmaFlushAllocation(ctx.allocator, staging_allocation, 0, size);

    VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationCreateInfo alloc_info{
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    if (vmaCreateBuffer(ctx.allocator, &buffer_info, &alloc_info,
                        &out_buffer, &out_allocation, nullptr) != VK_SUCCESS) {
        std::cerr << "Failed to create device-local buffer\n";
        vmaDestroyBuffer(ctx.allocator, staging_buffer, staging_allocation);
        return;
    }

    VkCommandBuffer cmd = beginSingleTimeCommands();
    VkBufferCopy copy{ .srcOffset = 0, .dstOffset = 0, .size = size };
    vkCmdCopyBuffer(cmd, staging_buffer, out_buffer, 1, &copy);
    //  Синхронизация копирования с последующим чтением вершинного и индексного буферов.
    VkBufferMemoryBarrier ready{
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = out_buffer,
        .offset = 0,
        .size = size,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                         0, 0, nullptr, 1, &ready, 0, nullptr);
    endSingleTimeCommands(cmd);

    vmaDestroyBuffer(ctx.allocator, staging_buffer, staging_allocation);
}

}

Mesh createPyramidMesh() {
    glm::vec3 v0(-0.5f, -0.5f,  0.5f);
    glm::vec3 v1( 0.5f, -0.5f,  0.5f);
    glm::vec3 v2( 0.5f, -0.5f, -0.5f);
    glm::vec3 v3(-0.5f, -0.5f, -0.5f);
    glm::vec3 v4( 0.0f,  0.5f,  0.0f);

    struct Tri {
        glm::vec3 p0, p1, p2;
        glm::vec2 uv0, uv1, uv2;
    };
    const Tri tris[] = {
        { v0, v1, v4, {0,1}, {1,1}, {0.5f,0} },
        { v1, v2, v4, {0,1}, {1,1}, {0.5f,0} },
        { v2, v3, v4, {0,1}, {1,1}, {0.5f,0} },
        { v3, v0, v4, {0,1}, {1,1}, {0.5f,0} },
        { v0, v2, v1, {0,1}, {1,1}, {1,0} },
        { v0, v3, v2, {0,1}, {0,0}, {1,0} },
    };

    std::vector<Vertex> vertices;
    vertices.reserve(18);
    for (const auto& t : tris) {
        addTriangle(vertices, t.p0, t.p1, t.p2, t.uv0, t.uv1, t.uv2);
    }

    std::vector<uint16_t> indices;
    indices.reserve(vertices.size());
    for (uint16_t i = 0; i < uint16_t(vertices.size()); ++i) {
        indices.push_back(i);
    }

    Mesh mesh;
    createBufferWithStaging(sizeof(Vertex) * vertices.size(),
                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                            vertices.data(),
                            mesh.vertex_buffer, mesh.vertex_allocation);
    createBufferWithStaging(sizeof(uint16_t) * indices.size(),
                            VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                            indices.data(),
                            mesh.index_buffer, mesh.index_allocation);

    mesh.vertex_count = static_cast<uint32_t>(vertices.size());
    mesh.index_count = static_cast<uint32_t>(indices.size());
    return mesh;
}

//  Создание пола 10 × 10 на уровне y = -0.5 (основание пирамиды).
Mesh createFloorMesh() {
    const float y = -0.5f;
    const float s = 5.0f;

    struct V {
        glm::vec3 p;
        glm::vec2 uv;
    };
    //  Четыре угла пола с текстурными координатами UV.
    const V corners[4] = {
        {{-s, y, -s}, {0, 0}},
        {{ s, y, -s}, {1, 0}},
        {{ s, y,  s}, {1, 1}},
        {{-s, y,  s}, {0, 1}},
    };

    //  Два треугольника с порядком вершин, дающим нормаль вверх.
    const uint16_t idx[6] = { 0, 2, 1, 0, 3, 2 };

    std::vector<Vertex> vertices;
    vertices.reserve(6);
    for (int i = 0; i < 6; ++i) {
        const V& c = corners[idx[i]];
        vertices.push_back({ {c.p.x, c.p.y, c.p.z}, {0.0f, 1.0f, 0.0f}, {c.uv.x, c.uv.y} });
    }

    std::vector<uint16_t> indices;
    indices.reserve(6);
    for (uint16_t i = 0; i < 6; ++i) indices.push_back(i);

    Mesh mesh;
    createBufferWithStaging(sizeof(Vertex) * vertices.size(),
                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                            vertices.data(),
                            mesh.vertex_buffer, mesh.vertex_allocation);
    createBufferWithStaging(sizeof(uint16_t) * indices.size(),
                            VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                            indices.data(),
                            mesh.index_buffer, mesh.index_allocation);
    mesh.vertex_count = static_cast<uint32_t>(vertices.size());
    mesh.index_count = static_cast<uint32_t>(indices.size());
    return mesh;
}

void destroyMesh(Mesh& mesh) {
    auto& ctx = graphics::internal::context;
    if (mesh.vertex_buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(ctx.allocator, mesh.vertex_buffer, mesh.vertex_allocation);
    }
    if (mesh.index_buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(ctx.allocator, mesh.index_buffer, mesh.index_allocation);
    }
    mesh = {};
}

Texture createTexture(const char* path) {
    auto& ctx = graphics::internal::context;

    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load(path, &w, &h, &channels, STBI_rgb_alpha);
    if (!pixels) {
        std::cerr << "Failed to load texture: " << path << "\n";
        return {};
    }
    const VkDeviceSize image_size = VkDeviceSize(w) * VkDeviceSize(h) * 4;

    VkBufferCreateInfo staging_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = image_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationCreateInfo staging_alloc{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
               | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    VkBuffer staging_buffer = VK_NULL_HANDLE;
    VmaAllocation staging_allocation = VK_NULL_HANDLE;
    VmaAllocationInfo staging_alloc_info{};
    if (vmaCreateBuffer(ctx.allocator, &staging_info, &staging_alloc,
                        &staging_buffer, &staging_allocation, &staging_alloc_info) != VK_SUCCESS) {
        std::cerr << "Failed to create staging buffer for texture\n";
        stbi_image_free(pixels);
        return {};
    }
    std::memcpy(staging_alloc_info.pMappedData, pixels, image_size);
    //  Сброс CPU-записи пикселей перед копированием текстуры на GPU.
    vmaFlushAllocation(ctx.allocator, staging_allocation, 0, image_size);
    stbi_image_free(pixels);

    Texture tex;
    VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { uint32_t(w), uint32_t(h), 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo image_alloc{
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    if (vmaCreateImage(ctx.allocator, &image_info, &image_alloc,
                       &tex.image, &tex.allocation, nullptr) != VK_SUCCESS) {
        std::cerr << "Failed to create Vulkan image for texture\n";
        vmaDestroyBuffer(ctx.allocator, staging_buffer, staging_allocation);
        return {};
    }

    VkCommandBuffer cmd = beginSingleTimeCommands();

    VkImageMemoryBarrier to_dst{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = tex.image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &to_dst);

    VkBufferImageCopy region{
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageOffset = { 0, 0, 0 },
        .imageExtent = { uint32_t(w), uint32_t(h), 1 },
    };
    vkCmdCopyBufferToImage(cmd, staging_buffer, tex.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier to_read{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = tex.image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &to_read);

    endSingleTimeCommands(cmd);

    vmaDestroyBuffer(ctx.allocator, staging_buffer, staging_allocation);

    VkImageViewCreateInfo view_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = tex.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(ctx.device, &view_info, nullptr, &tex.view) != VK_SUCCESS) {
        std::cerr << "Failed to create image view for texture\n";
        vmaDestroyImage(ctx.allocator, tex.image, tex.allocation);
        return {};
    }

    VkSamplerCreateInfo sampler_info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .maxLod = 0.0f,
    };
    if (vkCreateSampler(ctx.device, &sampler_info, nullptr, &tex.sampler) != VK_SUCCESS) {
        std::cerr << "Failed to create sampler for texture\n";
        vkDestroyImageView(ctx.device, tex.view, nullptr);
        vmaDestroyImage(ctx.allocator, tex.image, tex.allocation);
        return {};
    }

    return tex;
}

void destroyTexture(Texture& texture) {
    auto& ctx = graphics::internal::context;
    if (texture.sampler != VK_NULL_HANDLE) {
        vkDestroySampler(ctx.device, texture.sampler, nullptr);
    }
    if (texture.view != VK_NULL_HANDLE) {
        vkDestroyImageView(ctx.device, texture.view, nullptr);
    }
    if (texture.image != VK_NULL_HANDLE) {
        vmaDestroyImage(ctx.allocator, texture.image, texture.allocation);
    }
    texture = {};
}

//  Создание карты теней: depth image, представление глубины и сэмплер сравнения.
ShadowMap createShadowMap(uint32_t width, uint32_t height) {
    auto& ctx = graphics::internal::context;

    ShadowMap sm;
    sm.width = width;
    sm.height = height;

    VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_D32_SFLOAT, //  32-битная глубина с плавающей точкой.
        .extent = { width, height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        //  Изображение служит и вложением глубины, и читаемой текстурой.
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo image_alloc{
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    if (vmaCreateImage(ctx.allocator, &image_info, &image_alloc,
                       &sm.image, &sm.allocation, nullptr) != VK_SUCCESS) {
        std::cerr << "Failed to create shadow map image\n";
        return {};
    }

    VkImageViewCreateInfo view_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = sm.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_D32_SFLOAT,
        .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 }, //  Только глубина.
    };
    if (vkCreateImageView(ctx.device, &view_info, nullptr, &sm.view) != VK_SUCCESS) {
        std::cerr << "Failed to create shadow map image view\n";
        vmaDestroyImage(ctx.allocator, sm.image, sm.allocation);
        return {};
    }

    VkSamplerCreateInfo sampler_info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        //  За границей текстуры используется белый цвет границы (глубина 1).
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        //  Включение аппаратного сравнения глубины с оператором «меньше чем».
        .compareEnable = VK_TRUE,
        .compareOp = VK_COMPARE_OP_LESS,
        .maxLod = 0.0f,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
    };
    if (vkCreateSampler(ctx.device, &sampler_info, nullptr, &sm.sampler) != VK_SUCCESS) {
        std::cerr << "Failed to create shadow map sampler\n";
        vkDestroyImageView(ctx.device, sm.view, nullptr);
        vmaDestroyImage(ctx.allocator, sm.image, sm.allocation);
        return {};
    }

    return sm;
}

//  Освобождение всех Vulkan-ресурсов карты теней.
void destroyShadowMap(ShadowMap& shadow_map) {
    auto& ctx = graphics::internal::context;
    if (shadow_map.sampler != VK_NULL_HANDLE) {
        vkDestroySampler(ctx.device, shadow_map.sampler, nullptr);
    }
    if (shadow_map.view != VK_NULL_HANDLE) {
        vkDestroyImageView(ctx.device, shadow_map.view, nullptr);
    }
    if (shadow_map.image != VK_NULL_HANDLE) {
        vmaDestroyImage(ctx.allocator, shadow_map.image, shadow_map.allocation);
    }
    shadow_map = {};
}

}
