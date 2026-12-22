#include "application.hpp"
#include "graphics.hpp"   // абстракции меша (VkBuffer + VmaAllocation)

#include <imgui.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>  // glm::scale, glm::rotate, glm::translate, lookAt, perspective, ortho

#include <cstdio>
#include <vector>

// ============================================================================
// Анонимный namespace — все объекты видны только внутри этого файла.
// Здесь храним состояние приложения: пайплайн, лейаут, меш и пользовательские
// параметры из ImGui (флаги, углы, масштаб, сдвиг).
// ============================================================================
namespace {

VkPipeline pipeline = VK_NULL_HANDLE;             // графический пайплайн (шейдеры + состояния)
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE; // раскладка пайплайна (описывает push constants)

graphics::Mesh pyramid;                            // меш пирамиды (VkBuffer + VmaAllocation)

bool auto_rotate = true;        // флаг автовращения модели
bool use_perspective = true;    // true = Perspective, false = Orthographic
float rotation_angle = 0.0f;    // угол поворота модели вокруг Y

float scale_factor = 1.0f;      // масштаб модели
float translate_x = 0.0f;       // сдвиг по X
float translate_y = 0.0f;       // сдвиг по Y
float translate_z = 0.0f;       // сдвиг по Z

// Структура, которая передаётся в шейдер через push constants.
// Содержит 3 матрицы: model, view, proj (по 64 байта каждая = 192 байта).
struct Push {
    glm::mat4 model;
    glm::mat4 view;
    glm::mat4 proj;
} push;

// Загружает скомпилированный шейдер (.spv) в память GPU и создает VkShaderModule.
// Возвращает VK_NULL_HANDLE, если файл не открылся или создание модуля упало.
VkShaderModule loadShaderModule(const char* path) {
    // 1. Открываем .spv-файл в бинарном режиме
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        std::fprintf(stderr, "Cannot open shader %s\n", path);
        return VK_NULL_HANDLE;
    }

    // 2. Читаем весь файл в вектор<char>
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::rewind(f);
    std::vector<char> data(size);
    std::fread(data.data(), 1, size, f);
    std::fclose(f);

    // 3. Создаём VkShaderModule из байтов (pCode должен быть указателем на uint32_t)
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

// ============================================================================
// initialize() — создаёт объекты, которые нужны для отрисовки:
//   * меш пирамиды (vertex buffer),
//   * VkPipelineLayout (описывает push constants),
//   * VkPipeline (шейдеры + состояния конвейера).
// ============================================================================
bool initialize() {
    auto& ctx = graphics::internal::context;

    // 1. Создаём буфер с вершинами пирамиды.
    //    Если вершин 0 — что-то пошло не так (например, нет памяти), выходим.
    pyramid = graphics::createPyramidMesh();
    if (pyramid.vertex_count == 0) return false;

    // 2. Описываем push constants: сколько байт и на какой стадии доступны.
    //    В ЛР1 это три матрицы (192 байта), доступные только в вершинном шейдере.
    VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(glm::mat4) * 3,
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

    // 3. Загружаем шейдеры из .spv-файлов.
    //    Если хотя бы один не загрузился — выходим (иначе будет падение дальше).
    VkShaderModule vert = loadShaderModule("shaders/pyramid.vert.spv");
    VkShaderModule frag = loadShaderModule("shaders/pyramid.frag.spv");
    if (!vert || !frag) return false;

    // 4. Описываем стадии пайплайна (vertex + fragment) с точкой входа "main".
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT,
          .module = vert, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
          .module = frag, .pName = "main" },
    };

    // 5. Описываем формат вершины: 6 float (3 pos + 3 color) = 24 байта.
    VkVertexInputBindingDescription binding{
        .binding = 0,
        .stride = sizeof(float) * 6,           // 24 байта на вершину
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX, // данные приходят на каждую вершину
    };
    // Атрибут 0 (location=0) — позиция (offset 0), атрибут 1 (location=1) — цвет (offset 12).
    VkVertexInputAttributeDescription attrs[2] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = sizeof(float) * 3 },
    };

    VkPipelineVertexInputStateCreateInfo vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = attrs,
    };

    // 6. Собираем треугольники (TRIANGLE_LIST).
    VkPipelineInputAssemblyStateCreateInfo input_assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };

    // 7. Viewport и scissor сделаны динамическими — их значения будут
    //    выставляться каждый кадр в render() через vkCmdSetViewport/Scissor.
    //    Это позволяет не пересоздавать пайплайн при ресайзе окна.
    VkPipelineViewportStateCreateInfo viewport_state{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = nullptr,
        .scissorCount = 1, .pScissors = nullptr,
    };

    VkDynamicState dynamic_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = dynamic_states,
    };

    // 8. Растеризация: залитые полигоны, без отсечения задних граней,
    //    чтобы пирамиду было видно со всех сторон (актуально для ЛР1).
    VkPipelineRasterizationStateCreateInfo raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };

    // 9. Мультисэмплинг выключен (1 сэмпл).
    VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };

    // 10. Depth-тест включён — чтобы дальние грани не перекрывали ближние.
    VkPipelineDepthStencilStateCreateInfo depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };

    // 11. Все 4 канала цвета включены для записи.
    VkPipelineColorBlendAttachmentState blend_attach{
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                        | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend_attach,
    };

    // 12. Финальная сборка пайплайна.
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
        .renderPass = ctx.render_pass, // Render pass из шаблона (с depth-аттачментом)
        .subpass = 0,
    };
    if (vkCreateGraphicsPipelines(ctx.device, VK_NULL_HANDLE, 1, &pci, nullptr, &pipeline) != VK_SUCCESS) {
        std::fprintf(stderr, "Failed to create graphics pipeline\n");
        return false;
    }

    // 13. Шейдерные модули больше не нужны — пайплайн уже скомпилирован.
    vkDestroyShaderModule(ctx.device, vert, nullptr);
    vkDestroyShaderModule(ctx.device, frag, nullptr);

    return true;
}

// ============================================================================
// shutdown() — уничтожает всё, что было создано в initialize().
// Порядок важен: сначала ждём GPU, потом уничтожаем объекты.
// ============================================================================
void shutdown() {
    auto& ctx = graphics::internal::context;
    vkQueueWaitIdle(ctx.graphics_queue);

    if (pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(ctx.device, pipeline, nullptr);
    }
    if (pipeline_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(ctx.device, pipeline_layout, nullptr);
    }
    graphics::destroyMesh(pyramid); // освобождает VkBuffer через vmaDestroyBuffer
}

// ============================================================================
// update() — вызывается раз в кадр ДО render().
// Здесь мы:
//   1) рисуем окно ImGui со слайдерами/чекбоксами;
//   2) считаем матрицы model / view / proj и складываем их в push.
// ============================================================================
void update([[maybe_unused]] double time) {
    // ---- 1. Интерфейс ImGui ----
    ImGui::Begin("Pyramid Controls");

    // Переключатель проекции (две радиокнопки в одной строке).
    int mode = use_perspective ? 1 : 0;
    if (ImGui::RadioButton("Perspective", mode == 1)) use_perspective = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("Orthographic", mode == 0)) use_perspective = false;

    // Автовращение модели либо ручной угол.
    ImGui::Checkbox("Auto rotate", &auto_rotate);
    if (auto_rotate) rotation_angle = static_cast<float>(time);
    else ImGui::SliderFloat("Angle", &rotation_angle, 0.0f, 6.2831853f);

    // Трансформации модели.
    ImGui::Separator();
    ImGui::Text("Transformations:");
    ImGui::SliderFloat("Scale", &scale_factor, 0.1f, 3.0f);
    ImGui::SliderFloat("Translate X", &translate_x, -2.0f, 2.0f);
    ImGui::SliderFloat("Translate Y", &translate_y, -2.0f, 2.0f);
    ImGui::SliderFloat("Translate Z", &translate_z, -2.0f, 2.0f);

    ImGui::End();

    auto& ctx = graphics::internal::context;

    // ---- 2. Матрица модели: Model = T * R * S ----
    // ВАЖНО: порядок применения к вектору (справа налево): сначала S, потом R, потом T.
    glm::mat4 model = glm::scale(glm::mat4(1.0f), glm::vec3(scale_factor));
    model = glm::rotate(model, rotation_angle, glm::vec3(0, 1, 0));
    model = glm::translate(model, glm::vec3(translate_x, translate_y, translate_z));

    // ---- 3. Матрица вида (камера) ----
    // up = (0, -1, 0) — компенсация разницы систем координат OpenGL (glm) и Vulkan,
    // иначе изображение будет перевёрнуто.
    glm::mat4 view = glm::lookAt(
        glm::vec3(0.0f, 2.0f, 2.5f), // позиция камеры
        glm::vec3(0.0f, 0.0f, 0.0f), // куда смотрим (центр мира)
        glm::vec3(0.0f, -1.0f, 0.0f) // направление "вверх" для камеры
    );

    // Соотношение сторон окна — нужно, чтобы пирамида не растягивалась.
    float aspect = ctx.swapchain_extent.height
        ? float(ctx.swapchain_extent.width) / float(ctx.swapchain_extent.height)
        : 1.0f;

    // ---- 4. Матрица проекции ----
    glm::mat4 proj;
    if (use_perspective) {
        // Перспектива: дальние объекты меньше ближних, угол обзора 60°.
        proj = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 100.0f);
    } else {
        // Ортопроекция: параллельные лучи, размер не зависит от расстояния.
        // "Коробка" видимости задаётся s и aspect, near/far — [-10, 10],
        // потому что в ортопроекции отрицательный near допустим.
        float s = 2.0f;
        proj = glm::ortho(-s * aspect, s * aspect, -s, s, -10.0f, 10.0f);
    }

    // ---- 5. Записываем матрицы в push для передачи в шейдер ----
    push.model = model;
    push.view = view;
    push.proj = proj;
}

// ============================================================================
// render() — вызывается раз в кадр ПОСЛЕ update().
// Здесь мы записываем в командный буфер все команды отрисовки:
//   * начать render pass с очисткой цвета и глубины,
//   * выставить динамический viewport/scissor по текущему размеру окна,
//   * привязать пайплайн и вершины,
//   * отправить push constants,
//   * нарисовать 18 вершин,
//   * завершить render pass.
// ============================================================================
void render(const graphics::internal::FrameData& fd) {
    auto& ctx = graphics::internal::context;

    // 1. Начинаем запись командного буфера.
    VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(fd.command_buffer, &begin);

    // 2. Значения очистки: цвет фона и глубина (=1.0 — самое дальнее).
    VkClearValue clear_values[2]{};
    clear_values[0].color = {{0.08f, 0.08f, 0.12f, 1.0f}};
    clear_values[1].depthStencil = {1.0f, 0};

    // 3. Открываем render pass (framebuffer уже подготовлен графической подсистемой).
    VkRenderPassBeginInfo rp{
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = ctx.render_pass,
        .framebuffer = fd.framebuffer,
        .renderArea = { .offset = {0, 0}, .extent = ctx.swapchain_extent },
        .clearValueCount = 2,
        .pClearValues = clear_values,
    };
    vkCmdBeginRenderPass(fd.command_buffer, &rp, VK_SUBPASS_CONTENTS_INLINE);

    // 4. Динамический viewport/scissor под текущий размер swapchain.
    VkViewport viewport{
        0, 0,
        float(ctx.swapchain_extent.width),
        float(ctx.swapchain_extent.height),
        0, 1
    };
    VkRect2D scissor{{0, 0}, ctx.swapchain_extent};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);

    // 5. Привязываем пайплайн.
    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

    // 6. Привязываем буфер вершин.
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &pyramid.vertex_buffer, &offset);

    // 7. Передаём push constants (3 матрицы) в вершинный шейдер.
    vkCmdPushConstants(fd.command_buffer, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(push), &push);

    // 8. Команда отрисовки: 18 вершин (6 треугольников), без индексов.
    vkCmdDraw(fd.command_buffer, pyramid.vertex_count, 1, 0, 0);

    // 9. Завершаем render pass и командный буфер.
    vkCmdEndRenderPass(fd.command_buffer);
    vkEndCommandBuffer(fd.command_buffer);
}

} // namespace application