#include "application.hpp"
#include "graphics.hpp"  

#include <imgui.h>
#include <glm/glm.hpp> 
#include <glm/gtc/matrix_transform.hpp> 

#include <cstdio> 
#include <vector>

namespace {

VkPipeline pipeline = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
graphics::Mesh pyramid;

// ===== переменные камеры =====
// позиция вынесена в глобальную переменную, чтобы управлять из ImGui.
glm::vec3 cameraPos(0.0f, 1.5f, 3.0f);
float cameraYaw = -90.0f;
float cameraPitch = -15.0f;

// ===== параметры источника света =====
// появляется один направленный источник:
//   lightDir       — куда светит лампа (вектор в мировом пространстве);
//   lightColor     — цвет света;
//   lightIntensity — множитель яркости (позволяет "выключать" свет в 0).
glm::vec3 lightDir(-0.5f, -1.0f, -0.5f);
glm::vec3 lightColor(1.0f, 1.0f, 1.0f);
float lightIntensity = 1.0f;

// ===== параметры материала (модель Блинн-Фонга) =====
//   materialAlbedo          — базовый цвет материала (Diffuse);
//   materialSpecularColor   — цвет блика (Specular);
//   materialShininess       — коэффициент блеска (чем больше, тем уже блик);
//   ambientColor            — фоновый свет, чтобы теневые грани не были чёрными.
glm::vec3 materialAlbedo(0.8f, 0.8f, 0.8f);
glm::vec3 materialSpecularColor(1.0f, 1.0f, 1.0f);
float materialShininess = 32.0f;
glm::vec3 ambientColor(0.1f, 0.1f, 0.1f);

// ===== управление вращением модели =====
bool auto_rotate = true;
float rotation_angle = 0.0f;

// ===== структура push constants =====
// добавлены: позиция камеры, параметры света и материала.
// Поля-паддинги (float pad1, pad2, ...) нужны для выравнивания по правилам std140:
// каждый vec3 занимает 16 байт, чтобы совпадать с layout в GLSL.
struct PushConstants {
    glm::mat4 model;
    glm::mat4 view;
    glm::mat4 proj;
    glm::vec3 cameraPos; float pad1;              // новое: нужна фрагментному шейдеру для V
    glm::vec3 lightDir; float pad2;               // новое: направление света
    glm::vec3 lightColor; float pad3;             // новое: цвет * интенсивность
    glm::vec3 ambientColor; float pad4;           // новое: фоновая составляющая
    glm::vec3 materialAlbedo; float materialShininess;        // новое: альбедо и блеск
    glm::vec3 materialSpecularColor; float pad5;  // новое: цвет блика
} push;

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

    // =====  push constants доступны и фрагментному шейдеру =====
    // освещение считается во фрагментном шейдере, поэтому добавляем и его.
    // Размер блока теперь = sizeof(PushConstants), а не 3 матрицы.
    VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = sizeof(PushConstants),
    };

    VkPipelineLayoutCreateInfo pl_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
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

    // =====  смысл второго атрибута =====
    // теперь вместо цвета хранится нормаль. Код биндинга не изменился, но
    // интерпретация location=1 другая — это нормаль (vec3 normal).
    VkVertexInputBindingDescription binding{
        .binding = 0,
        .stride = sizeof(float) * 6,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attrs[2] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = sizeof(float) * 3 },
    };

    VkPipelineVertexInputStateCreateInfo vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = attrs,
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
        .cullMode = VK_CULL_MODE_NONE, // включить отсечение задних граней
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
    graphics::destroyMesh(pyramid);
}

void update([[maybe_unused]] double time) {
    // ===== окно ImGui расширено ====
    // добавлены блоки Camera, Directional Light, Material.
    // Всё, что ниже, — новые слайдеры, которые пишут в глобальные переменные,
    // объявленные в анонимном namespace.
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
    ImGui::ColorEdit3("Albedo", &materialAlbedo.x);             
    ImGui::ColorEdit3("Specular Color", &materialSpecularColor.x); 
    ImGui::SliderFloat("Shininess", &materialShininess, 1.0f, 256.0f); 
    ImGui::ColorEdit3("Ambient", &ambientColor.x);              

    ImGui::Separator();
    ImGui::Checkbox("Auto rotate", &auto_rotate);                
    if (auto_rotate) rotation_angle = static_cast<float>(time);
    else ImGui::SliderFloat("Angle", &rotation_angle, 0.0f, 6.2831853f);

    ImGui::End();

    auto& ctx = graphics::internal::context;

    // ===== модель упрощена =====
    // базовое задание оставлено только вращение вокруг Y,
    // чтобы упростить сцену и сосредоточиться на освещении.
    push.model = glm::rotate(glm::mat4(1.0f), rotation_angle, glm::vec3(0, 1, 0));

    // ===== камера =====
    // позиция берётся из cameraPos (управляется слайдерами),
    // а цель всегда — центр мира (0,0,0).
    // up = (0, -1, 0) — компенсация разницы координат OpenGL (glm) и Vulkan.
    glm::vec3 camTarget(0.0f, 0.0f, 0.0f);
    push.view = glm::lookAt(cameraPos, camTarget, glm::vec3(0, -1, 0));

    // Проекция: оставлена только перспектива (в ЛР1 был выбор
    // Perspective/Orthographic, но в базовом задании ЛР2 это не требуется).
    float aspect = ctx.swapchain_extent.height ? float(ctx.swapchain_extent.width) / float(ctx.swapchain_extent.height) : 1.0f;
    push.proj = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 100.0f);

    // ===== заполнение остальных полей push constants =====
    // В ЛР1 здесь были только 3 матрицы. Теперь нужно передать в шейдер
    // камеру (для расчёта V = normalize(cameraPos - fragPos)), свет и материал.
    push.cameraPos = cameraPos;
    push.lightDir = glm::normalize(lightDir);                    // нормализуем, чтобы длина была 1
    push.lightColor = lightColor * lightIntensity;               // объединяем цвет и интенсивность
    push.ambientColor = ambientColor;
    push.materialAlbedo = materialAlbedo;
    push.materialShininess = materialShininess;
    push.materialSpecularColor = materialSpecularColor;
}

void render(const graphics::internal::FrameData& fd) {
    auto& ctx = graphics::internal::context;

    VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(fd.command_buffer, &begin);

    VkClearValue clear_values[2]{};
    clear_values[0].color = {{0.1f, 0.1f, 0.15f, 1.0f}};  // цвет фона чуть другой, чем в ЛР1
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

    // ===== флаги stageFlags для push constants =====
    // данные нужны и фрагментному шейдеру (освещение),
    // поэтому добавляем VK_SHADER_STAGE_FRAGMENT_BIT.
    vkCmdPushConstants(fd.command_buffer, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(PushConstants), &push);

    vkCmdDraw(fd.command_buffer, pyramid.vertex_count, 1, 0, 0);

    vkCmdEndRenderPass(fd.command_buffer);
    vkEndCommandBuffer(fd.command_buffer);
}

} // namespace application