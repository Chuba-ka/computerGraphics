#include "application.hpp"
#include "tetrahedron.hpp"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using geometry::Vec3;
struct alignas(16) Vec4 { float x, y, z, w; };
struct Scene {
    std::array<float, 16> model;
    Vec4 cameraPosition, cameraRight, cameraUp, cameraForward, projection;
    Vec4 lightDirection, lightColor, ambient, albedo, specular;
    Vec4 options; 
};
static_assert(sizeof(Scene) == 240);
struct Vertex { Vec3 position, normal; float triangle; };
Scene scene{};
Vec3 camera{0, 0, 4}, cameraAngles{}, modelAngles{0.35f, 0.55f, 0};
bool perspective = true, wireframe = false, autoRotate = false, faceColors = true;
bool draggingModel = false;
float zoom = 1;
float fov = 45, nearPlane = 0.1f, farPlane = 100;
Vec3 lightDirection{-0.4f, -0.7f, -1};
Vec4 lightColor{1, 1, 1, 1}, ambient{1, 1, 1, 0.12f};
Vec4 albedo{1, 1, 1, 1}, specular{1, 1, 1, 32};
VkBuffer vertices{}, uniform{};
VmaAllocation verticesAllocation{}, uniformAllocation{};
void* uniformMapped{};
VkDescriptorSetLayout descriptorLayout{};
VkDescriptorPool descriptorPool{};
VkDescriptorSet descriptor{};
VkPipelineLayout pipelineLayout{};
VkPipeline pipeline{}, wirePipeline{};
uint32_t vertexCount{}, edgeVertexCount{};
void check(VkResult result) {
    if (result != VK_SUCCESS) throw std::runtime_error("Vulkan error: " + std::to_string(result));
}
VkShaderModule loadShader(const char* name) {
    std::ifstream file(std::string(SHADER_DIR) + "/" + name, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error(std::string("Cannot open shader: ") + name);
    const auto size = file.tellg();
    if (size <= 0 || size % 4 != 0) throw std::runtime_error("Invalid SPIR-V size");
    std::vector<uint32_t> code(static_cast<size_t>(size) / 4);
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(code.data()), size)) throw std::runtime_error("Cannot read shader");
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = static_cast<size_t>(size); info.pCode = code.data();
    VkShaderModule module;
    check(vkCreateShaderModule(graphics::internal::context.device, &info, nullptr, &module));
    return module;
}
void createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer& buffer,
                  VmaAllocation& allocation, void** mapped) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size; info.usage = usage;
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo details{};
    check(vmaCreateBuffer(graphics::internal::context.allocator, &info, &alloc, &buffer, &allocation, &details));
    *mapped = details.pMappedData;
}
}

namespace application {
void shutdown() {
    const auto& c = graphics::internal::context;
    vkDeviceWaitIdle(c.device);
    vkDestroyPipeline(c.device, pipeline, nullptr);
    vkDestroyPipeline(c.device, wirePipeline, nullptr);
    vkDestroyPipelineLayout(c.device, pipelineLayout, nullptr);
    vkDestroyDescriptorPool(c.device, descriptorPool, nullptr);
    vkDestroyDescriptorSetLayout(c.device, descriptorLayout, nullptr);
    if (uniform) vmaDestroyBuffer(c.allocator, uniform, uniformAllocation);
    if (vertices) vmaDestroyBuffer(c.allocator, vertices, verticesAllocation);
}
bool initialize() {
    const auto& c = graphics::internal::context;
    VkShaderModule vert{}, frag{};
    try {
        std::vector<Vertex> data;
        const auto mesh = geometry::truncatedTetrahedron();
        for (const auto& face : mesh.faces) {
            const auto a = mesh.vertices[face.vertices[0]];
            const auto normal = geometry::normalized(geometry::cross(
                mesh.vertices[face.vertices[1]] - a, mesh.vertices[face.vertices[2]] - a));
            for (size_t i = 1; i + 1 < face.vertices.size(); ++i) {
                data.push_back({a, normal, face.vertices.size() == 3 ? 1.0f : 0.0f});
                data.push_back({mesh.vertices[face.vertices[i]], normal, face.vertices.size() == 3 ? 1.0f : 0.0f});
                data.push_back({mesh.vertices[face.vertices[i + 1]], normal, face.vertices.size() == 3 ? 1.0f : 0.0f});
            }
        }
        vertexCount = static_cast<uint32_t>(data.size());
        for (const auto& edge : mesh.edges) {
            data.push_back({mesh.vertices[edge[0]], {}, 0});
            data.push_back({mesh.vertices[edge[1]], {}, 0});
        }
        edgeVertexCount = static_cast<uint32_t>(data.size()) - vertexCount;
        void* mapped;
        createBuffer(data.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices, verticesAllocation, &mapped);
        std::memcpy(mapped, data.data(), data.size() * sizeof(Vertex));
        check(vmaFlushAllocation(c.allocator, verticesAllocation, 0, VK_WHOLE_SIZE));
        createBuffer(sizeof(Scene), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniform, uniformAllocation, &uniformMapped);
        VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layout.bindingCount = 1; layout.pBindings = &binding;
        check(vkCreateDescriptorSetLayout(c.device, &layout, nullptr, &descriptorLayout));
        VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = 1; pool.poolSizeCount = 1; pool.pPoolSizes = &poolSize;
        check(vkCreateDescriptorPool(c.device, &pool, nullptr, &descriptorPool));
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = descriptorPool; allocate.descriptorSetCount = 1; allocate.pSetLayouts = &descriptorLayout;
        check(vkAllocateDescriptorSets(c.device, &allocate, &descriptor));
        VkDescriptorBufferInfo bufferInfo{uniform, 0, sizeof(Scene)};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = descriptor; write.dstBinding = 0; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &bufferInfo;
        vkUpdateDescriptorSets(c.device, 1, &write, 0, nullptr);
        VkPipelineLayoutCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineInfo.setLayoutCount = 1; pipelineInfo.pSetLayouts = &descriptorLayout;
        check(vkCreatePipelineLayout(c.device, &pipelineInfo, nullptr, &pipelineLayout));
        vert = loadShader("lighting.vert.spv"); frag = loadShader("lighting.frag.spv");
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (auto& stage : stages) { stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; stage.pName = "main"; }
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vert;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = frag;
        VkVertexInputBindingDescription vertexBinding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attributes[] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
                                                         {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
                                                         {2, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, triangle)}};
        VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        input.vertexBindingDescriptionCount = 1; input.pVertexBindingDescriptions = &vertexBinding;
        input.vertexAttributeDescriptionCount = 3; input.pVertexAttributeDescriptions = attributes;
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1; viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL; raster.cullMode = VK_CULL_MODE_BACK_BIT;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = VK_TRUE; depth.depthWriteEnable = VK_TRUE; depth.depthCompareOp = VK_COMPARE_OP_LESS;
        VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1; blend.pAttachments = &blendAttachment;
        VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = dynamicStates;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &input; info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &samples;
        info.pDepthStencilState = &depth; info.pColorBlendState = &blend; info.pDynamicState = &dynamic;
        info.layout = pipelineLayout; info.renderPass = c.render_pass;
        check(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        raster.cullMode = VK_CULL_MODE_NONE;
        depth.depthTestEnable = VK_FALSE;
        depth.depthWriteEnable = VK_FALSE;
        check(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &info, nullptr, &wirePipeline));
        vkDestroyShaderModule(c.device, vert, nullptr); vkDestroyShaderModule(c.device, frag, nullptr);
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Lighting initialization failed: " << e.what() << '\n';
        vkDestroyShaderModule(c.device, vert, nullptr); vkDestroyShaderModule(c.device, frag, nullptr);
        shutdown(); return false;
    }
}

void update([[maybe_unused]] double time) {
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({350, 680}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Lab 2 - Camera and lighting");
    ImGui::TextUnformatted("Truncated tetrahedron | Blinn-Phong");
    ImGui::TextUnformatted("12 vertices, 18 edges, 8 faces");
    ImGui::TextWrapped("4 triangles + 4 hexagons | truncation: 1/3");
    ImGui::Checkbox("Perspective projection", &perspective);
    ImGui::Checkbox("Wireframe (all edges)", &wireframe);
    ImGui::Checkbox("Auto rotate", &autoRotate);
    ImGui::SliderFloat("Zoom", &zoom, 0.3f, 2.0f);
    if (ImGui::Button("Reset view")) {
        camera = {0, 0, 4}; cameraAngles = {}; modelAngles = {0.35f, 0.55f, 0};
        fov = 45; nearPlane = 0.1f; farPlane = 100; zoom = 1; autoRotate = false;
    }
    ImGui::TextWrapped("Drag outside this panel to rotate. Scroll to zoom.");
    if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::DragFloat3("Position", &camera.x, 0.05f);
        ImGui::SliderAngle("Pitch", &cameraAngles.x, -180, 180);
        ImGui::SliderAngle("Yaw", &cameraAngles.y, -180, 180);
        ImGui::SliderAngle("Roll", &cameraAngles.z, -180, 180);
        ImGui::SliderFloat("Field of view", &fov, 10, 120, "%.1f deg");
        ImGui::DragFloat("Near plane", &nearPlane, 0.01f, 0.01f, 10);
        ImGui::DragFloat("Far plane", &farPlane, 1, 0.02f, 1000);
        nearPlane = std::clamp(nearPlane, 0.01f, 10.0f);
        farPlane = std::max(farPlane, nearPlane + 0.01f);
        if (ImGui::Button("Reset camera")) { camera = {0, 0, 4}; cameraAngles = {}; fov = 45; nearPlane = 0.1f; farPlane = 100; }
    }
    if (ImGui::CollapsingHeader("Directional light", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::DragFloat3("Ray direction", &lightDirection.x, 0.02f);
        ImGui::TextWrapped("Direction in which the light travels (world space).");
        ImGui::ColorEdit3("Light color", &lightColor.x);
        ImGui::SliderFloat("Light intensity", &lightColor.w, 0, 5);
    }
    if (ImGui::CollapsingHeader("Ambient light", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::ColorEdit3("Ambient color", &ambient.x);
        ImGui::SliderFloat("Ambient intensity", &ambient.w, 0, 1);
    }
    if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("Separate face colors", &faceColors);
        ImGui::TextWrapped("Orange triangles and blue hexagons, tinted by albedo.");
        ImGui::ColorEdit3("Albedo", &albedo.x);
        ImGui::ColorEdit3("Specular color", &specular.x);
        ImGui::SliderFloat("Shininess", &specular.w, 1, 256);
    }
    if (ImGui::CollapsingHeader("Model")) {
        ImGui::SliderAngle("Model X", &modelAngles.x);
        ImGui::SliderAngle("Model Y", &modelAngles.y);
        ImGui::SliderAngle("Model Z", &modelAngles.z);
    }
    ImGui::End();
    const auto& io = ImGui::GetIO();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) draggingModel = !io.WantCaptureMouse;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) draggingModel = false;
    if (draggingModel && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        modelAngles.y += io.MouseDelta.x * 0.01f;
        modelAngles.x += io.MouseDelta.y * 0.01f;
    }
    if (!io.WantCaptureMouse) zoom = std::clamp(zoom + io.MouseWheel * 0.1f, 0.3f, 2.0f);
    if (autoRotate) modelAngles.y = std::remainder(modelAngles.y + io.DeltaTime * 0.45f, 6.2831853f);
}

void render(const graphics::internal::FrameData& fd) {
    const auto& c = graphics::internal::context;
    // prepare() has waited for the previous frame before this shared UBO is updated.
    scene.model = {};
    for (int i = 0; i < 3; ++i) {
        Vec3 axis{};
        if (i == 0) axis.x = 1; else if (i == 1) axis.y = 1; else axis.z = 1;
        const auto r = geometry::rotate(axis, modelAngles);
        scene.model[i * 4] = r.x; scene.model[i * 4 + 1] = r.y; scene.model[i * 4 + 2] = r.z;
    }
    scene.model[15] = 1;
    auto vector = [](Vec3 v) { return Vec4{v.x, v.y, v.z, 0}; };
    scene.cameraPosition = vector(camera);
    scene.cameraRight = vector(geometry::rotate({1, 0, 0}, cameraAngles));
    scene.cameraUp = vector(geometry::rotate({0, 1, 0}, cameraAngles));
    scene.cameraForward = vector(geometry::rotate({0, 0, -1}, cameraAngles));
    scene.projection = {std::tan(fov * 3.14159265f / 360),
        static_cast<float>(c.swapchain_extent.width) / c.swapchain_extent.height, nearPlane, farPlane};
    scene.lightDirection = vector(geometry::dot(lightDirection, lightDirection) > 1e-10f
        ? geometry::normalized(lightDirection) : Vec3{0, 0, -1});
    scene.lightColor = lightColor; scene.ambient = ambient; scene.albedo = albedo; scene.specular = specular;
    scene.options = {perspective ? 1.0f : 0.0f, zoom, faceColors ? 1.0f : 0.0f, wireframe ? 1.0f : 0.0f};
    std::memcpy(uniformMapped, &scene, sizeof(scene));
    check(vmaFlushAllocation(c.allocator, uniformAllocation, 0, VK_WHOLE_SIZE));
    check(vkResetCommandBuffer(fd.command_buffer, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(fd.command_buffer, &begin));
    const VkClearValue clears[] = {{.color = {{0.025f, 0.035f, 0.055f, 1}}}, {.depthStencil = {1, 0}}};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = c.render_pass; pass.framebuffer = fd.framebuffer;
    pass.renderArea.extent = c.swapchain_extent; pass.clearValueCount = 2; pass.pClearValues = clears;
    vkCmdBeginRenderPass(fd.command_buffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0, 0, static_cast<float>(c.swapchain_extent.width), static_cast<float>(c.swapchain_extent.height), 0, 1};
    VkRect2D scissor{{0, 0}, c.swapchain_extent};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);
    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframe ? wirePipeline : pipeline);
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &vertices, &offset);
    vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &descriptor, 0, nullptr);
    vkCmdDraw(fd.command_buffer, wireframe ? edgeVertexCount : vertexCount, 1, wireframe ? vertexCount : 0, 0);
    vkCmdEndRenderPass(fd.command_buffer);
    check(vkEndCommandBuffer(fd.command_buffer));
}
} 
