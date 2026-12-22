#include "application.hpp"
#include "graphics.hpp"  

#include <imgui.h>
#include <glm/glm.hpp> 
#include <glm/gtc/matrix_transform.hpp> 

#include <cstring>  
#include <cstdio> 
#include <vector>

namespace {

VkPipeline pipeline = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
graphics::Mesh pyramid;
graphics::Texture texture;   // добавлена текстура

glm::vec3 cameraPos(0.0f, 1.5f, 3.0f);
float cameraYaw = -90.0f;
float cameraPitch = -15.0f;

glm::vec3 lightDir(-0.5f, -1.0f, -0.5f);
glm::vec3 lightColor(1.0f, 1.0f, 1.0f);
float lightIntensity = 1.0f;

// materialAlbedo удалён, так как альбедо теперь берётся из текстуры
glm::vec3 materialSpecularColor(1.0f, 1.0f, 1.0f);
float materialShininess = 32.0f;
glm::vec3 ambientColor(0.1f, 0.1f, 0.1f);

bool auto_rotate = true;
float rotation_angle = 0.0f;

// PushConstants заменены на ObjectUBO для использования динамического uniform буфера
// materialAlbedo убран, materialShininess перенесён к materialSpecularColor
struct ObjectUBO {
    glm::mat4 model;
    glm::mat4 view;
    glm::mat4 proj;
    glm::vec3 cameraPos; float pad1;
    glm::vec3 lightDir; float pad2;
    glm::vec3 lightColor; float pad3;
    glm::vec3 ambientColor; float pad4;
    glm::vec3 materialSpecularColor; float materialShininess;
} ubo_data;

// добавлены переменные для дескрипторов и динамического UBO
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

} // namespace

namespace application {

bool initialize() {
    auto& ctx = graphics::internal::context;

    pyramid = graphics::createPyramidMesh();
    if (pyramid.vertex_count == 0) return false;

    // загрузка текстуры из файловой системы
    texture = graphics::createTexture("textures/picture.jpg");
    if (texture.image == VK_NULL_HANDLE) {
        std::fprintf(stderr, "Failed to create texture\n");
        return false;
    }

    // создание layout дескрипторов (binding 0 - динамический UBO, binding 1 - текстура)
    VkDescriptorSetLayoutBinding bindings[2] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, // динамический UBO
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, // текстура
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo dsl_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx.device, &dsl_info, nullptr, &descriptor_set_layout) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create descriptor set layout\n");
        return false;
    }

    // создание пула дескрипторов
    VkDescriptorPoolSize pool_sizes[2] = {
        { .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .descriptorCount = 1 },
        { .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1 },
    };
    VkDescriptorPoolCreateInfo pool_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 2,
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(ctx.device, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create descriptor pool\n");
        return false;
    }

    // выделение одного набора дескрипторов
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

    // создание динамического UBO с выравниванием по minUniformBufferOffsetAlignment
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

    // запись дескрипторов (UBO и текстура)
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

    // PipelineLayout теперь использует дескрипторы вместо push constants
    VkPipelineLayoutCreateInfo pl_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descriptor_set_layout,
        .pushConstantRangeCount = 0, // push constants больше не используются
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

    // stride увеличен до 8 float (pos + normal + uv), добавлен атрибут location=2
    VkVertexInputBindingDescription binding{
        .binding = 0,
        .stride = sizeof(float) * 8,   // pos(3) + normal(3) + uv(2)
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attrs[3] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = sizeof(float) * 3 },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = sizeof(float) * 6 }, // ЛР3: текстурные координаты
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

    vkDestroyShaderModule(ctx.device, vert, nullptr);
    vkDestroyShaderModule(ctx.device, frag, nullptr);

    return true;
}

void shutdown() {
    auto& ctx = graphics::internal::context;
    vkQueueWaitIdle(ctx.graphics_queue);

    if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(ctx.device, pipeline, nullptr);
    if (pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(ctx.device, pipeline_layout, nullptr);
    // уничтожение новых объектов (descriptor pool, layout, UBO)
    if (descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(ctx.device, descriptor_pool, nullptr);
    if (descriptor_set_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx.device, descriptor_set_layout, nullptr);
    if (ubo_buffer != VK_NULL_HANDLE) vmaDestroyBuffer(ctx.allocator, ubo_buffer, ubo_allocation);
    graphics::destroyTexture(texture);   // уничтожение текстуры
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
    ImGui::ColorEdit3("Specular Color", &materialSpecularColor.x);   // убран слайдер Albedo
    ImGui::SliderFloat("Shininess", &materialShininess, 1.0f, 256.0f); 
    ImGui::ColorEdit3("Ambient", &ambientColor.x);              

    ImGui::Separator();
    ImGui::Checkbox("Auto rotate", &auto_rotate);                
    if (auto_rotate) rotation_angle = static_cast<float>(time);
    else ImGui::SliderFloat("Angle", &rotation_angle, 0.0f, 6.2831853f);

    ImGui::End();

    auto& ctx = graphics::internal::context;

    //заполнение ubo_data вместо push
    ubo_data.model = glm::rotate(glm::mat4(1.0f), rotation_angle, glm::vec3(0, 1, 0));
    glm::vec3 camTarget(0.0f, 0.0f, 0.0f);
    ubo_data.view = glm::lookAt(cameraPos, camTarget, glm::vec3(0, -1, 0));
    float aspect = ctx.swapchain_extent.height ? float(ctx.swapchain_extent.width) / float(ctx.swapchain_extent.height) : 1.0f;
    ubo_data.proj = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 100.0f);
    ubo_data.cameraPos = cameraPos;
    ubo_data.lightDir = glm::normalize(lightDir);
    ubo_data.lightColor = lightColor * lightIntensity;
    ubo_data.ambientColor = ambientColor;
    ubo_data.materialShininess = materialShininess;
    ubo_data.materialSpecularColor = materialSpecularColor;

    // копирование данных UBO в видеопамять
    std::memcpy(ubo_mapped, &ubo_data, sizeof(ObjectUBO));
}

void render(const graphics::internal::FrameData& fd) {
    auto& ctx = graphics::internal::context;

    VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(fd.command_buffer, &begin);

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

    // привязка набора дескрипторов с dynamic offset вместо vkCmdPushConstants
    uint32_t dynamic_offset = 0;
    vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipeline_layout, 0, 1, &descriptor_set,
                            1, &dynamic_offset);

    // привязка индексного буфера и отрисовка через vkCmdDrawIndexed
    vkCmdBindIndexBuffer(fd.command_buffer, pyramid.index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(fd.command_buffer, pyramid.index_count, 1, 0, 0, 0);

    vkCmdEndRenderPass(fd.command_buffer);
    vkEndCommandBuffer(fd.command_buffer);
}

} // namespace application