#include "application.hpp"
#include "graphics.hpp"

#include <imgui.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

//  offsetof для проверки расположения полей расширенного UBO.
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <vector>

namespace {

VkPipeline pipeline = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
//  Отдельный графический конвейер и его layout для записи карты глубины.
VkPipeline shadow_pipeline = VK_NULL_HANDLE;
VkPipelineLayout shadow_pipeline_layout = VK_NULL_HANDLE;

//  Отдельные дескрипторы для UBO теневого прохода.
VkDescriptorSetLayout shadow_descriptor_set_layout = VK_NULL_HANDLE;
VkDescriptorPool shadow_descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSet shadow_descriptor_set = VK_NULL_HANDLE;

//  UBO теневого прохода хранит матрицу пространства источника света.
struct ShadowUBO {
    glm::mat4 light_space_matrix;
} shadow_ubo_data;

//  Буфер, выделенная память и отображённый адрес ShadowUBO.
VkBuffer shadow_ubo_buffer = VK_NULL_HANDLE;
VmaAllocation shadow_ubo_allocation = VK_NULL_HANDLE;
void* shadow_ubo_mapped = nullptr;

//  Параметры тени: половина ширины и высоты ортопроекции и смещение глубины.
float shadow_ortho_size = 5.0f;
float shadow_depth_bias = 1.25f;

graphics::Mesh pyramid;
//  Геометрия пола, принимающего тень от пирамиды.
graphics::Mesh floor_mesh;
graphics::Texture texture;
//  Отдельная текстура глубины с сэмплером сравнения.
graphics::ShadowMap shadow_map;

//  Текстура, дескриптор и отдельный uniform-буфер пола.
graphics::Texture floor_texture;
VkDescriptorSet floor_descriptor_set = VK_NULL_HANDLE;
VkBuffer floor_ubo_buffer = VK_NULL_HANDLE;
VmaAllocation floor_ubo_allocation = VK_NULL_HANDLE;
void* floor_ubo_mapped = nullptr;

glm::vec3 cameraPos(0.0f, 1.5f, 3.0f);
float cameraYaw = -90.0f;
float cameraPitch = -15.0f;

glm::vec3 lightDir(-0.5f, -1.0f, -0.5f);
glm::vec3 lightColor(1.0f, 1.0f, 1.0f);
float lightIntensity = 1.0f;

glm::vec3 materialSpecularColor(1.0f, 1.0f, 1.0f);
float materialShininess = 32.0f;
glm::vec3 ambientColor(0.1f, 0.1f, 0.1f);

bool auto_rotate = true;
float rotation_angle = 0.0f;

struct ObjectUBO {
    glm::mat4 model;
    glm::mat4 view;
    glm::mat4 proj;
    glm::vec3 cameraPos; float pad1;
    glm::vec3 lightDir; float pad2;
    glm::vec3 lightColor; float pad3;
    glm::vec3 ambientColor; float pad4;
    glm::vec3 materialSpecularColor; float materialShininess;
    glm::mat4 light_space_matrix; //  для сравнения глубины в основном фрагментном шейдере.
} ubo_data;

//  Проверка размеров и смещений полей C++ на соответствие std140 в GLSL.
static_assert(sizeof(glm::mat4) == 64);
static_assert(offsetof(ObjectUBO, cameraPos) == 192);
static_assert(offsetof(ObjectUBO, lightDir) == 208);
static_assert(offsetof(ObjectUBO, lightColor) == 224);
static_assert(offsetof(ObjectUBO, ambientColor) == 240);
static_assert(offsetof(ObjectUBO, materialSpecularColor) == 256);
static_assert(offsetof(ObjectUBO, materialShininess) == 268);
static_assert(offsetof(ObjectUBO, light_space_matrix) == 272);
static_assert(sizeof(ObjectUBO) == 336);

//  Данные пола для основного прохода.
ObjectUBO floor_ubo_data;
VkDescriptorSetLayout descriptor_set_layout = VK_NULL_HANDLE;
VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
VkBuffer ubo_buffer = VK_NULL_HANDLE;
VmaAllocation ubo_allocation = VK_NULL_HANDLE;
void* ubo_mapped = nullptr;
VkDeviceSize ubo_aligned_size = 0;

VkShaderModule loadShaderModule(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::fprintf(stderr, "Cannot open shader %s\n", path); return VK_NULL_HANDLE; }
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::rewind(f);
    std::vector<char> data(size);
    std::fread(data.data(), 1, size, f);
    std::fclose(f);

    VkShaderModuleCreateInfo ci{
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = data.size(),
        .pCode = reinterpret_cast<const uint32_t*>(data.data()),
    };
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(graphics::internal::context.device, &ci, nullptr, &module) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create shader module\n");
    }
    return module;
}

}

namespace application {

bool initialize() {
    //  Отладочный вывод этапов инициализации.
    std::fprintf(stderr, "DEBUG: app init start\n");
    auto& ctx = graphics::internal::context;
    //  Отладочный вывод после получения контекста.
    std::fprintf(stderr, "DEBUG: after ctx\n");

    pyramid = graphics::createPyramidMesh();
    //  Отладочный вывод после создания пирамиды.
    std::fprintf(stderr, "DEBUG: after pyramid\n");
    if (pyramid.vertex_count == 0) return false;

    //  Создание геометрии пола.
    floor_mesh = graphics::createFloorMesh();
    std::fprintf(stderr, "DEBUG: after floor mesh\n");
    if (floor_mesh.vertex_count == 0) return false;

    texture = graphics::createTexture("textures/picture.jpg");
    //  Отладочная проверка загрузки текстуры пирамиды.
    std::fprintf(stderr, "DEBUG: after picture texture\n");
    if (texture.image == VK_NULL_HANDLE) {
        std::fprintf(stderr, "Failed to create texture\n");
        return false;
    }

    //  Загрузка отдельной текстуры пола.
    floor_texture = graphics::createTexture("textures/floor.jpg");
    std::fprintf(stderr, "DEBUG: after floor texture\n");
    if (floor_texture.image == VK_NULL_HANDLE) {
        std::fprintf(stderr, "Failed to create floor texture\n");
        return false;
    }

    //  Создание карты теней разрешением 2048 × 2048.
    shadow_map = graphics::createShadowMap(2048, 2048);
    std::fprintf(stderr, "DEBUG: after shadow map\n");
    if (shadow_map.image == VK_NULL_HANDLE) {
        std::fprintf(stderr, "Failed to create shadow map\n");
        return false;
    }
    std::fprintf(stderr, "DEBUG: shadow_map.image = %p, view = %p, sampler = %p\n",
                 (void*)shadow_map.image, (void*)shadow_map.view, (void*)shadow_map.sampler);


    //  Расширение layout основного прохода с двух привязок до трёх.
    VkDescriptorSetLayoutBinding bindings[3] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            //  Новая привязка карты теней для фрагментного шейдера.
            .binding = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo dsl_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        //  Учитываем третью привязку.
        .bindingCount = 3,
        .pBindings = bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx.device, &dsl_info, nullptr, &descriptor_set_layout) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create descriptor set layout\n");
        return false;
    }

    //  Увеличение пула: два UBO и четыре комбинированных сэмплера для двух объектов.
    VkDescriptorPoolSize pool_sizes[2] = {
        { .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .descriptorCount = 2 },
        { .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 4 },
    };
    VkDescriptorPoolCreateInfo pool_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        //  Два набора дескрипторов: пирамида и пол.
        .maxSets = 2,
        .poolSizeCount = 2,
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(ctx.device, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create descriptor pool\n");
        return false;
    }

    VkDescriptorSetAllocateInfo ds_alloc{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &descriptor_set_layout,
    };
    if (vkAllocateDescriptorSets(ctx.device, &ds_alloc, &descriptor_set) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to allocate descriptor set\n");
        return false;
    }

    //  Выделение отдельного набора дескрипторов пола.
    VkDescriptorSetAllocateInfo ds_alloc_floor{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &descriptor_set_layout,
    };
    if (vkAllocateDescriptorSets(ctx.device, &ds_alloc_floor, &floor_descriptor_set) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to allocate floor descriptor set\n");
        return false;
    }

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.physical_device, &props);
    VkDeviceSize alignment = props.limits.minUniformBufferOffsetAlignment;
    ubo_aligned_size = (sizeof(ObjectUBO) + alignment - 1) & ~(alignment - 1);

    VkBufferCreateInfo ubo_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = ubo_aligned_size,
        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationCreateInfo ubo_alloc{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
               | VMA_ALLOCATION_CREATE_MAPPED_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    VmaAllocationInfo ubo_alloc_info{};
    if (vmaCreateBuffer(ctx.allocator, &ubo_info, &ubo_alloc,
                        &ubo_buffer, &ubo_allocation, &ubo_alloc_info) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create UBO\n");
        return false;
    }
    ubo_mapped = ubo_alloc_info.pMappedData;
    //  Отладочная проверка отображённого адреса UBO пирамиды.
    std::fprintf(stderr, "DEBUG: ubo_mapped = %p\n", ubo_mapped);

    //  Создание и отображение отдельного UBO пола.
    VmaAllocationInfo floor_ubo_alloc_info{};
    if (vmaCreateBuffer(ctx.allocator, &ubo_info, &ubo_alloc,
                        &floor_ubo_buffer, &floor_ubo_allocation, &floor_ubo_alloc_info) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create floor UBO\n");
        return false;
    }
    floor_ubo_mapped = floor_ubo_alloc_info.pMappedData;
    std::fprintf(stderr, "DEBUG: floor_ubo_mapped = %p\n", floor_ubo_mapped);

    VkDescriptorBufferInfo buffer_info{
        .buffer = ubo_buffer,
        .offset = 0,
        .range = ubo_aligned_size,
    };
    VkDescriptorImageInfo image_info{
        .sampler = texture.sampler,
        .imageView = texture.view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptor_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .pBufferInfo = &buffer_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &image_info,
        },
    };
    vkUpdateDescriptorSets(ctx.device, 2, writes, 0, nullptr);

    //  Привязка UBO и текстуры пола к его набору дескрипторов.
    VkDescriptorBufferInfo floor_buffer_info{
        .buffer = floor_ubo_buffer,
        .offset = 0,
        .range = ubo_aligned_size,
    };
    VkDescriptorImageInfo floor_image_info{
        .sampler = floor_texture.sampler,
        .imageView = floor_texture.view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet floor_writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = floor_descriptor_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .pBufferInfo = &floor_buffer_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = floor_descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &floor_image_info,
        },
    };
    vkUpdateDescriptorSets(ctx.device, 2, floor_writes, 0, nullptr);

    //  Привязка одной карты теней и её сэмплера к binding 2 обоих объектов.
    VkDescriptorImageInfo shadow_image_info{
        .sampler = shadow_map.sampler,
        .imageView = shadow_map.view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet shadow_writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptor_set,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &shadow_image_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = floor_descriptor_set,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &shadow_image_info,
        },
    };
    vkUpdateDescriptorSets(ctx.device, 2, shadow_writes, 0, nullptr);

    VkPipelineLayoutCreateInfo pl_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descriptor_set_layout,
        .pushConstantRangeCount = 0,
        .pPushConstantRanges = nullptr,
    };
    if (vkCreatePipelineLayout(ctx.device, &pl_info, nullptr, &pipeline_layout) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create pipeline layout\n");
        return false;
    }

    VkShaderModule vert = loadShaderModule("shaders/pyramid.vert.spv");
    VkShaderModule frag = loadShaderModule("shaders/pyramid.frag.spv");
    if (!vert || !frag) return false;

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT,
          .module = vert, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
          .module = frag, .pName = "main" },
    };

    VkVertexInputBindingDescription binding{
        .binding = 0,
        .stride = sizeof(float) * 8,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attrs[3] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = sizeof(float) * 3 },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = sizeof(float) * 6 },
    };

    VkPipelineVertexInputStateCreateInfo vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 3, .pVertexAttributeDescriptions = attrs,
    };

    VkPipelineInputAssemblyStateCreateInfo input_assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };

    VkPipelineViewportStateCreateInfo viewport_state{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = nullptr,
        .scissorCount = 1, .pScissors = nullptr,
    };

    VkDynamicState dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = dynamic_states,
    };

    VkPipelineRasterizationStateCreateInfo raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };

    VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };

    VkPipelineDepthStencilStateCreateInfo depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };

    VkPipelineColorBlendAttachmentState blend_attach{
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                        | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend_attach,
    };

    VkGraphicsPipelineCreateInfo pci{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = pipeline_layout,
        .renderPass = ctx.render_pass,
        .subpass = 0,
    };
    if (vkCreateGraphicsPipelines(ctx.device, VK_NULL_HANDLE, 1, &pci, nullptr, &pipeline) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create graphics pipeline\n");
        return false;
    }

    //  Layout теневого прохода: один обычный UBO, доступный вершинному шейдеру.
    VkDescriptorSetLayoutBinding shadow_binding{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
    };
    VkDescriptorSetLayoutCreateInfo shadow_dsl_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &shadow_binding,
    };
    if (vkCreateDescriptorSetLayout(ctx.device, &shadow_dsl_info, nullptr, &shadow_descriptor_set_layout) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create shadow descriptor set layout\n");
        return false;
    }

    //  Отдельный пул дескрипторов для теневого прохода.
    VkDescriptorPoolSize shadow_pool_size{
        .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1,
    };
    VkDescriptorPoolCreateInfo shadow_pool_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = &shadow_pool_size,
    };
    if (vkCreateDescriptorPool(ctx.device, &shadow_pool_info, nullptr, &shadow_descriptor_pool) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create shadow descriptor pool\n");
        return false;
    }

    //  Выделение набора дескрипторов теневого прохода.
    VkDescriptorSetAllocateInfo shadow_ds_alloc{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = shadow_descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &shadow_descriptor_set_layout,
    };
    if (vkAllocateDescriptorSets(ctx.device, &shadow_ds_alloc, &shadow_descriptor_set) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to allocate shadow descriptor set\n");
        return false;
    }

    //  Создание выровненного буфера для матрицы света.
    VkDeviceSize shadow_ubo_size = (sizeof(ShadowUBO) + alignment - 1) & ~(alignment - 1);
    VkBufferCreateInfo shadow_ubo_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = shadow_ubo_size,
        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationInfo shadow_ubo_alloc_info{};
    if (vmaCreateBuffer(ctx.allocator, &shadow_ubo_info, &ubo_alloc,
                        &shadow_ubo_buffer, &shadow_ubo_allocation, &shadow_ubo_alloc_info) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create shadow UBO\n");
        return false;
    }
    shadow_ubo_mapped = shadow_ubo_alloc_info.pMappedData;
    std::fprintf(stderr, "DEBUG: shadow_ubo_mapped = %p\n", shadow_ubo_mapped);

    //  Запись ShadowUBO в дескриптор теневого прохода.
    VkDescriptorBufferInfo shadow_buffer_info{
        .buffer = shadow_ubo_buffer,
        .offset = 0,
        .range = sizeof(ShadowUBO),
    };
    VkWriteDescriptorSet shadow_write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = shadow_descriptor_set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .pBufferInfo = &shadow_buffer_info,
    };
    vkUpdateDescriptorSets(ctx.device, 1, &shadow_write, 0, nullptr);

    //  Push Constants передают матрицу модели каждого объекта только в теневом проходе.
    VkPushConstantRange shadow_push_range{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(glm::mat4),
    };
    //  Layout теневого конвейера объединяет ShadowUBO и диапазон Push Constants.
    VkPipelineLayoutCreateInfo shadow_pl_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &shadow_descriptor_set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &shadow_push_range,
    };
    if (vkCreatePipelineLayout(ctx.device, &shadow_pl_info, nullptr, &shadow_pipeline_layout) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create shadow pipeline layout\n");
        return false;
    }

    //  Загрузка нового depth-only вершинного шейдера.
    VkShaderModule shadow_vert = loadShaderModule("shaders/shadow.vert.spv");
    std::fprintf(stderr, "DEBUG: shadow_vert = %p\n", (void*)shadow_vert);
    if (!shadow_vert) return false;

    //  Теневой конвейер имеет только вершинную стадию.
    VkPipelineShaderStageCreateInfo shadow_stage{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_VERTEX_BIT,
        .module = shadow_vert,
        .pName = "main",
    };

    //  Используем существующий формат вершины, но читаем только позицию.
    VkVertexInputBindingDescription shadow_binding_desc{
        .binding = 0,
        .stride = sizeof(float) * 8,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription shadow_attr{
        .location = 0,
        .binding = 0,
        .format = VK_FORMAT_R32G32B32_SFLOAT,
        .offset = 0,
    };
    VkPipelineVertexInputStateCreateInfo shadow_vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &shadow_binding_desc,
        .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &shadow_attr,
    };

    //  Настройка сборки треугольников теневого конвейера.
    VkPipelineInputAssemblyStateCreateInfo shadow_input_assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };

    //  Область отрисовки будет задана по размеру карты теней.
    VkPipelineViewportStateCreateInfo shadow_viewport_state{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = nullptr,
        .scissorCount = 1, .pScissors = nullptr,
    };

    //  Дополнительное динамическое состояние Depth Bias.
    VkDynamicState shadow_dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS };
    VkPipelineDynamicStateCreateInfo shadow_dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 3, .pDynamicStates = shadow_dynamic_states,
    };

    //  Включение смещения глубины при растеризации теневого прохода.
    VkPipelineRasterizationStateCreateInfo shadow_raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = VK_TRUE,
        .lineWidth = 1.0f,
    };

    //  Карта теней создаётся без мультисэмплинга.
    VkPipelineMultisampleStateCreateInfo shadow_multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };

    //  Тест и запись глубины: сохраняется ближайшая к свету геометрия.
    VkPipelineDepthStencilStateCreateInfo shadow_depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };

    //  Цветовые вложения не нужны: записывается только глубина.
    VkPipelineColorBlendStateCreateInfo shadow_blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 0, .pAttachments = nullptr,
    };

    //  Формат depth attachment для Dynamic Rendering вместо VkRenderPass.
    VkPipelineRenderingCreateInfo shadow_rendering_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 0,
        .pColorAttachmentFormats = nullptr,
        .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT,
    };

    //  Создание теневого конвейера без VkRenderPass, с одной вершинной стадией.
    VkGraphicsPipelineCreateInfo shadow_pci{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &shadow_rendering_info,
        .stageCount = 1, .pStages = &shadow_stage,
        .pVertexInputState = &shadow_vertex_input,
        .pInputAssemblyState = &shadow_input_assembly,
        .pViewportState = &shadow_viewport_state,
        .pRasterizationState = &shadow_raster,
        .pMultisampleState = &shadow_multisample,
        .pDepthStencilState = &shadow_depth,
        .pColorBlendState = &shadow_blend,
        .pDynamicState = &shadow_dynamic,
        .layout = shadow_pipeline_layout,
        .renderPass = VK_NULL_HANDLE,
    };
    if (vkCreateGraphicsPipelines(ctx.device, VK_NULL_HANDLE, 1, &shadow_pci, nullptr, &shadow_pipeline) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create shadow pipeline\n");
        return false;
    }
    std::fprintf(stderr, "DEBUG: shadow_pipeline = %p\n", (void*)shadow_pipeline);

    //  Освобождение модуля нового шейдера после создания конвейера.
    vkDestroyShaderModule(ctx.device, shadow_vert, nullptr);
    vkDestroyShaderModule(ctx.device, vert, nullptr);
    vkDestroyShaderModule(ctx.device, frag, nullptr);

    return true;
}

void shutdown() {
    auto& ctx = graphics::internal::context;
    vkQueueWaitIdle(ctx.graphics_queue);

    if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(ctx.device, pipeline, nullptr);
    if (pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(ctx.device, pipeline_layout, nullptr);
    if (descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(ctx.device, descriptor_pool, nullptr);
    if (descriptor_set_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx.device, descriptor_set_layout, nullptr);
    if (ubo_buffer != VK_NULL_HANDLE) vmaDestroyBuffer(ctx.allocator, ubo_buffer, ubo_allocation);
    //  Освобождение теневого конвейера, дескрипторов, UBO и карты теней.
    if (shadow_pipeline != VK_NULL_HANDLE) vkDestroyPipeline(ctx.device, shadow_pipeline, nullptr);
    if (shadow_pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(ctx.device, shadow_pipeline_layout, nullptr);
    if (shadow_descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(ctx.device, shadow_descriptor_pool, nullptr);
    if (shadow_descriptor_set_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx.device, shadow_descriptor_set_layout, nullptr);
    if (shadow_ubo_buffer != VK_NULL_HANDLE) vmaDestroyBuffer(ctx.allocator, shadow_ubo_buffer, shadow_ubo_allocation);
    graphics::destroyShadowMap(shadow_map);
    graphics::destroyTexture(texture);
    //  Освобождение UBO, текстуры и геометрии пола.
    if (floor_ubo_buffer != VK_NULL_HANDLE) vmaDestroyBuffer(ctx.allocator, floor_ubo_buffer, floor_ubo_allocation);
    graphics::destroyTexture(floor_texture);
    graphics::destroyMesh(floor_mesh);
    graphics::destroyMesh(pyramid);
}

void update([[maybe_unused]] double time) {
    ImGui::Begin("Scene Controls");

    ImGui::Text("Camera");
    ImGui::SliderFloat("Camera X", &cameraPos.x, -5.0f, 5.0f);
    ImGui::SliderFloat("Camera Y", &cameraPos.y, -5.0f, 5.0f);
    ImGui::SliderFloat("Camera Z", &cameraPos.z, -5.0f, 5.0f);

    ImGui::Separator();
    ImGui::Text("Directional Light");
    ImGui::SliderFloat("Light Dir X", &lightDir.x, -1.0f, 1.0f);
    ImGui::SliderFloat("Light Dir Y", &lightDir.y, -1.0f, 1.0f);
    ImGui::SliderFloat("Light Dir Z", &lightDir.z, -1.0f, 1.0f);
    ImGui::ColorEdit3("Light Color", &lightColor.x);
    ImGui::SliderFloat("Light Intensity", &lightIntensity, 0.0f, 5.0f);

    ImGui::Separator();
    ImGui::Text("Material");
    ImGui::ColorEdit3("Specular Color", &materialSpecularColor.x);
    ImGui::SliderFloat("Shininess", &materialShininess, 1.0f, 256.0f);
    ImGui::ColorEdit3("Ambient", &ambientColor.x);

    ImGui::Separator();
    //  Новые элементы ImGui для размера ортопроекции и Depth Bias.
    ImGui::Text("Shadow");
    ImGui::SliderFloat("Ortho Size", &shadow_ortho_size, 1.0f, 20.0f);
    ImGui::SliderFloat("Depth Bias", &shadow_depth_bias, 0.0f, 5.0f);

    ImGui::Separator();
    ImGui::Checkbox("Auto rotate", &auto_rotate);
    if (auto_rotate) rotation_angle = static_cast<float>(time);
    else ImGui::SliderFloat("Angle", &rotation_angle, 0.0f, 6.2831853f);

    ImGui::End();

    auto& ctx = graphics::internal::context;

    ubo_data.model = glm::rotate(glm::mat4(1.0f), rotation_angle, glm::vec3(0, 1, 0));
    glm::vec3 camTarget(0.0f, 0.0f, 0.0f);
    //  Защита LookAt от совпадения позиции камеры с целью.
    glm::vec3 eye = cameraPos;
    if (glm::dot(eye - camTarget, eye - camTarget) < 0.000001f) {
        eye = glm::vec3(0.0f, 1.5f, 3.0f);
    }
    //  Выбор корректного up-вектора при взгляде вдоль вертикальной оси.
    glm::vec3 camera_up(0.0f, 1.0f, 0.0f);
    if (glm::abs(glm::dot(glm::normalize(camTarget - eye), camera_up)) > 0.99f) {
        camera_up = glm::vec3(0.0f, 0.0f, 1.0f);
    }
    //  Явно используем правостороннюю матрицу вида камеры.
    ubo_data.view = glm::lookAtRH(eye, camTarget, camera_up);
    float aspect = ctx.swapchain_extent.height ? float(ctx.swapchain_extent.width) / float(ctx.swapchain_extent.height) : 1.0f;
    //  Проекция камеры с диапазоном глубины [0, 1] и переворотом Y для Vulkan.
    ubo_data.proj = glm::perspectiveRH_ZO(glm::radians(60.0f), aspect, 0.1f, 100.0f);
    ubo_data.proj[1][1] *= -1.0f;
    //  Передаём проверенную позицию камеры.
    ubo_data.cameraPos = eye;
    //  Защита от нормализации нулевого направления света.
    glm::vec3 direction = lightDir;
    if (glm::dot(direction, direction) < 0.000001f) {
        direction = glm::vec3(-0.5f, -1.0f, -0.5f);
    }
    ubo_data.lightDir = glm::normalize(direction);
    ubo_data.lightColor = lightColor * lightIntensity;
    ubo_data.ambientColor = ambientColor;
    ubo_data.materialShininess = materialShininess;
    ubo_data.materialSpecularColor = materialSpecularColor;

    //  Пол неподвижен (единичная матрица модели), остальные параметры общие с пирамидой.
    floor_ubo_data.model = glm::mat4(1.0f);
    floor_ubo_data.view = ubo_data.view;
    floor_ubo_data.proj = ubo_data.proj;
    floor_ubo_data.cameraPos = ubo_data.cameraPos;
    floor_ubo_data.lightDir = ubo_data.lightDir;
    floor_ubo_data.lightColor = ubo_data.lightColor;
    floor_ubo_data.ambientColor = ubo_data.ambientColor;
    floor_ubo_data.materialShininess = ubo_data.materialShininess;
    floor_ubo_data.materialSpecularColor = ubo_data.materialSpecularColor;

    //  Построение виртуальной камеры направленного света; позиция противоположна направлению лучей.
    glm::vec3 sun_dir = ubo_data.lightDir;
    glm::vec3 sun_pos = -sun_dir * 10.0f;
    //  Выбор up-вектора, исключающий вырожденную матрицу LookAt.
    glm::vec3 sun_up(0.0f, 1.0f, 0.0f);
    if (glm::abs(glm::dot(sun_dir, sun_up)) > 0.99f) {
        sun_up = glm::vec3(0.0f, 0.0f, 1.0f);
    }
    //  Матрица вида источника света и ортографическая проекция с глубиной [0, 1].
    glm::mat4 light_view = glm::lookAtRH(sun_pos, glm::vec3(0.0f), sun_up);
    glm::mat4 light_proj = glm::orthoRH_ZO(-shadow_ortho_size, shadow_ortho_size,
                                           -shadow_ortho_size, shadow_ortho_size,
                                           0.1f, 50.0f);
    //  Объединение проекции и вида света; положительный viewport согласован с UV в шейдере.
    shadow_ubo_data.light_space_matrix = light_proj * light_view;

    //  Одна и та же матрица света передаётся обоим объектам основного прохода.
    ubo_data.light_space_matrix = shadow_ubo_data.light_space_matrix;
    floor_ubo_data.light_space_matrix = shadow_ubo_data.light_space_matrix;

    std::memcpy(ubo_mapped, &ubo_data, sizeof(ObjectUBO));
    //  Обновление новых UBO пола и теневого прохода каждый кадр.
    std::memcpy(floor_ubo_mapped, &floor_ubo_data, sizeof(ObjectUBO));
    std::memcpy(shadow_ubo_mapped, &shadow_ubo_data, sizeof(ShadowUBO));
    //  Обеспечение видимости CPU-записей в UBO для GPU, включая некогерентную память.
    vmaFlushAllocation(ctx.allocator, ubo_allocation, 0, sizeof(ObjectUBO));
    vmaFlushAllocation(ctx.allocator, floor_ubo_allocation, 0, sizeof(ObjectUBO));
    vmaFlushAllocation(ctx.allocator, shadow_ubo_allocation, 0, sizeof(ShadowUBO));
}

void render(const graphics::internal::FrameData& fd) {
    auto& ctx = graphics::internal::context;

    //  Проверка готовности ресурсов теневого прохода.
    if (shadow_pipeline == VK_NULL_HANDLE || shadow_map.image == VK_NULL_HANDLE || shadow_ubo_mapped == nullptr) {
        std::fprintf(stderr, "DEBUG: shadow objects not initialized (pipeline=%p, image=%p, ubo_mapped=%p)\n",
                     (void*)shadow_pipeline, (void*)shadow_map.image, shadow_ubo_mapped);
        return;
    }

    VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(fd.command_buffer, &begin);

    //  Перед записью переводим карту в DEPTH_ATTACHMENT_OPTIMAL; старое содержимое не нужно.
    {
        VkImageMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = shadow_map.image,
            .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(fd.command_buffer,
                             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    //  Dynamic Rendering: подключаем карту глубины, очищаем до 1.0 и сохраняем результат.
    VkRenderingAttachmentInfo depth_attachment{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = shadow_map.view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = { .depthStencil = { 1.0f, 0 } },
    };
    //  Область теневого прохода совпадает с размером карты, цветовых вложений нет.
    VkRenderingInfo rendering_info{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = { .offset = {0, 0}, .extent = { shadow_map.width, shadow_map.height } },
        .layerCount = 1,
        .colorAttachmentCount = 0,
        .pColorAttachments = nullptr,
        .pDepthAttachment = &depth_attachment,
    };
    //  Начало внеэкранного теневого прохода без VkRenderPass и VkFramebuffer.
    vkCmdBeginRendering(fd.command_buffer, &rendering_info);

    //  Привязка теневого конвейера и дескриптора матрицы света.
    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shadow_pipeline);
    vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            shadow_pipeline_layout, 0, 1, &shadow_descriptor_set,
                            0, nullptr);

    //  Viewport и scissor соответствуют разрешению карты теней.
    VkViewport shadow_viewport{
        0, 0,
        float(shadow_map.width),
        float(shadow_map.height),
        0, 1
    };
    VkRect2D shadow_scissor{{0, 0}, {shadow_map.width, shadow_map.height}};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &shadow_viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &shadow_scissor);
    //  Смещение глубины из ImGui: постоянный и зависящий от наклона коэффициенты.
    vkCmdSetDepthBias(fd.command_buffer, shadow_depth_bias, 0.0f, shadow_depth_bias);

    //  Рисование пирамиды в карту глубины с её текущей матрицей вращения.
    VkDeviceSize shadow_offset = 0;
    vkCmdPushConstants(fd.command_buffer, shadow_pipeline_layout,
                       VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &ubo_data.model);
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &pyramid.vertex_buffer, &shadow_offset);
    vkCmdBindIndexBuffer(fd.command_buffer, pyramid.index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(fd.command_buffer, pyramid.index_count, 1, 0, 0, 0);

    //  Записываем глубину пола в ту же карту теней с его матрицей модели.
    vkCmdPushConstants(fd.command_buffer, shadow_pipeline_layout,
                       VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(glm::mat4), &floor_ubo_data.model);
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &floor_mesh.vertex_buffer, &shadow_offset);
    vkCmdBindIndexBuffer(fd.command_buffer, floor_mesh.index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(fd.command_buffer, floor_mesh.index_count, 1, 0, 0, 0);

    //  Завершение записи карты теней.
    vkCmdEndRendering(fd.command_buffer);

    //  Синхронизация записи глубины и чтения во фрагментном шейдере, переход в SHADER_READ_ONLY_OPTIMAL.
    {
        VkImageMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = shadow_map.image,
            .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(fd.command_buffer,
                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    VkClearValue clear_values[2]{};
    clear_values[0].color = {{0.1f, 0.1f, 0.15f, 1.0f}};
    clear_values[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rp{
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = ctx.render_pass,
        .framebuffer = fd.framebuffer,
        .renderArea = { .offset = {0, 0}, .extent = ctx.swapchain_extent },
        .clearValueCount = 2,
        .pClearValues = clear_values,
    };
    vkCmdBeginRenderPass(fd.command_buffer, &rp, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{
        0, 0,
        float(ctx.swapchain_extent.width),
        float(ctx.swapchain_extent.height),
        0, 1
    };
    VkRect2D scissor{{0, 0}, ctx.swapchain_extent};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);

    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &pyramid.vertex_buffer, &offset);

    uint32_t dynamic_offset = 0;
    vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline_layout, 0, 1, &descriptor_set,
                            1, &dynamic_offset);

    //  Повторная привязка вершинного буфера пирамиды (избыточна, уже привязан выше).
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &pyramid.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(fd.command_buffer, pyramid.index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(fd.command_buffer, pyramid.index_count, 1, 0, 0, 0);

    //  Второй объект основного прохода: собственный UBO и текстура, общая карта теней.
    vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline_layout, 0, 1, &floor_descriptor_set,
                            1, &dynamic_offset);
    //  Привязка геометрии пола и её индексная отрисовка в основном проходе.
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &floor_mesh.vertex_buffer, &offset);
    vkCmdBindIndexBuffer(fd.command_buffer, floor_mesh.index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(fd.command_buffer, floor_mesh.index_count, 1, 0, 0, 0);

    vkCmdEndRenderPass(fd.command_buffer);
    vkEndCommandBuffer(fd.command_buffer);
}

}
