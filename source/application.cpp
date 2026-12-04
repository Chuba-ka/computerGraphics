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
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <functional>
#include <memory>

namespace {
using geometry::Vec3;
struct alignas(16) Vec4 { float x, y, z, w; };
struct Scene {
    std::array<float, 16> model;
    Vec4 cameraPosition, cameraRight, cameraUp, cameraForward, projection;
    Vec4 lightDirection, lightColor, ambient, albedo, specular;
    Vec4 options;
    std::array<float, 16> lightViewProjection;
};
static_assert(offsetof(Scene, lightViewProjection) == 240 && sizeof(Scene) == 304);
struct Vertex { Vec3 position, normal; float triangle; float uv[2]; };
Scene scene{};
Vec3 camera{0, 0, 4}, cameraAngles{}, modelAngles{0.35f, 0.55f, 0};
bool perspective = true, wireframe = false, autoRotate = false, faceColors = false;
bool draggingModel = false;
float zoom = 1;
float fov = 45, nearPlane = 0.1f, farPlane = 100;
Vec3 lightDirection{-0.4f, -0.7f, -1};
float shadowWidth = 10.0f;
float shadowDepthBias = 4.0f, shadowSlopeBias = 1.5f;
Vec4 lightColor{1, 1, 1, 1}, ambient{1, 1, 1, 0.12f};
Vec4 albedo{1, 1, 1, 1}, specular{1, 1, 1, 32};
bool textured = true;
VkBuffer vertices{}, indices{}, uniform{};
VmaAllocation indicesAllocation{};
VkImage texture{};
VmaAllocation textureAllocation{};
VkImageView textureView{};
VkSampler textureSampler{};
constexpr VkExtent2D shadowExtent{2048, 2048};
VkFormat shadowFormat{};
VkImage shadowImage{};
VmaAllocation shadowAllocation{};
VkImageView shadowView{};
VkSampler shadowSampler{};
VkDeviceSize uniformStride{};
VkCommandPool uploadPool{};


VmaAllocation verticesAllocation{}, uniformAllocation{};
void* uniformMapped{};
VkDescriptorSetLayout descriptorLayout{};
VkDescriptorPool descriptorPool{};
VkDescriptorSet descriptor{};
VkPipelineLayout pipelineLayout{};
VkPipeline pipeline{}, wirePipeline{}, shadowPipeline{};
uint32_t indexCount{}, edgeIndexCount{}, floorFirstIndex{};
constexpr uint32_t floorIndexCount = 6;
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
// Uploads finish before staging memory is released or rendering starts.
void upload(const std::function<void(VkCommandBuffer)>& record) {
    const auto& c = graphics::internal::context;
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = uploadPool; alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; alloc.commandBufferCount = 1;
    VkCommandBuffer cmd{};
    check(vkAllocateCommandBuffers(c.device, &alloc, &cmd));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin));
    record(cmd);
    check(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    check(vkQueueSubmit(c.graphics_queue, 1, &submit, VK_NULL_HANDLE));
    check(vkQueueWaitIdle(c.graphics_queue));
    vkFreeCommandBuffers(c.device, uploadPool, 1, &cmd);
}
void deviceBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage,
                  VkBuffer& buffer, VmaAllocation& allocation) {
    const auto& c = graphics::internal::context;
    VkBuffer staging{}; VmaAllocation stagingAllocation{}; void* mapped{};
    createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging, stagingAllocation, &mapped);
    try {
        std::memcpy(mapped, data, size);
        check(vmaFlushAllocation(c.allocator, stagingAllocation, 0, VK_WHOLE_SIZE));
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size; info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        check(vmaCreateBuffer(c.allocator, &info, &alloc, &buffer, &allocation, nullptr));
        upload([&](VkCommandBuffer cmd) {
            VkBufferCopy copy{0, 0, size};
            vkCmdCopyBuffer(cmd, staging, buffer, 1, &copy);
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = usage == VK_BUFFER_USAGE_VERTEX_BUFFER_BIT ? VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT : VK_ACCESS_INDEX_READ_BIT;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = buffer; barrier.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
        });
    } catch (...) { vmaDestroyBuffer(c.allocator, staging, stagingAllocation); throw; }
    vmaDestroyBuffer(c.allocator, staging, stagingAllocation);
}
void createTexture() {
    const auto& c = graphics::internal::context;
    int width{}, height{}, channels{};
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load(TEXTURE_PATH, &width, &height, &channels, STBI_rgb_alpha), stbi_image_free);
    if (!pixels) throw std::runtime_error(std::string("Cannot load texture: ") + TEXTURE_PATH + ": " + stbi_failure_reason());
    const VkDeviceSize size = VkDeviceSize(width) * height * 4;
    VkBuffer staging{}; VmaAllocation stagingAllocation{}; void* mapped{};
    createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging, stagingAllocation, &mapped);
    try {
        std::memcpy(mapped, pixels.get(), size);
        check(vmaFlushAllocation(c.allocator, stagingAllocation, 0, VK_WHOLE_SIZE));
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D; image.format = VK_FORMAT_R8G8B8A8_SRGB;
        image.extent = {uint32_t(width), uint32_t(height), 1};
        image.mipLevels = 1; image.arrayLayers = 1; image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE; alloc.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        check(vmaCreateImage(c.allocator, &image, &alloc, &texture, &textureAllocation, nullptr));
        upload([&](VkCommandBuffer cmd) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = texture; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = image.extent;
            vkCmdCopyBufferToImage(cmd, staging, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        });
    } catch (...) { vmaDestroyBuffer(c.allocator, staging, stagingAllocation); throw; }
    vmaDestroyBuffer(c.allocator, staging, stagingAllocation);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = texture; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = VK_FORMAT_R8G8B8A8_SRGB;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    check(vkCreateImageView(c.device, &view, nullptr, &textureView));
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    check(vkCreateSampler(c.device, &sampler, nullptr, &textureSampler));
}

void createShadowMap() {
    const auto& c = graphics::internal::context;
    constexpr VkFormatFeatureFlags2 required = VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
    for (VkFormat format : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties3 features{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 properties{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &features};
        vkGetPhysicalDeviceFormatProperties2(c.physical_device, format, &properties);
        if ((features.optimalTilingFeatures & required) == required) {
            shadowFormat = format;
            break;
        }
    }
    if (shadowFormat == VK_FORMAT_UNDEFINED)
        throw std::runtime_error("No depth format supports shadow map comparisons");

    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = shadowFormat;
    image.extent = {shadowExtent.width, shadowExtent.height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    check(vmaCreateImage(c.allocator, &image, &allocation, &shadowImage, &shadowAllocation, nullptr));

    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = shadowImage;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = shadowFormat;
    view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    check(vkCreateImageView(c.device, &view, nullptr, &shadowView));

    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.compareEnable = VK_TRUE;
    sampler.compareOp = VK_COMPARE_OP_LESS;
    check(vkCreateSampler(c.device, &sampler, nullptr, &shadowSampler));
}

std::array<float, 16> lightViewProjection(Vec3 direction) {
    constexpr Vec3 target{0, 0, 0};
    constexpr float nearDepth = 0.1f, farDepth = 24.0f;
    const Vec3 eye = target - direction * 12.0f;
    const Vec3 forward = geometry::normalized(target - eye);
    const Vec3 referenceUp = std::abs(forward.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
    const Vec3 right = geometry::normalized(geometry::cross(forward, referenceUp));
    const Vec3 up = geometry::cross(right, forward);

    // Scale the LookAt rows by orthographic projection and map depth into [0, 1].
    const Vec3 x = right * (2.0f / shadowWidth);
    const Vec3 y = up * (-2.0f / shadowWidth);
    const Vec3 z = forward * (1.0f / (farDepth - nearDepth));
    return {x.x, y.x, z.x, 0,
            x.y, y.y, z.y, 0,
            x.z, y.z, z.z, 0,
            -geometry::dot(x, eye), -geometry::dot(y, eye),
            -geometry::dot(z, eye) - nearDepth / (farDepth - nearDepth), 1};
}

void bindScene(VkCommandBuffer cmd, uint32_t dynamicOffset) {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1,
                            &descriptor, 1, &dynamicOffset);
}

void renderShadowMap(VkCommandBuffer cmd) {
    constexpr VkPipelineStageFlags depthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                 VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    // prepare() waits for the previous frame. The clear replaces all previous depths.
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = shadowImage;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, depthStages,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = shadowView;
    attachment.imageLayout = barrier.newLayout;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = shadowExtent;
    rendering.layerCount = 1;
    rendering.pDepthAttachment = &attachment;
    vkCmdBeginRendering(cmd, &rendering);

    const VkViewport viewport{0, 0, float(shadowExtent.width), float(shadowExtent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
    vkCmdSetDepthBias(cmd, shadowDepthBias, 0.0f, shadowSlopeBias);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
    bindScene(cmd, 0);
    vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
    bindScene(cmd, static_cast<uint32_t>(uniformStride));
    vkCmdDrawIndexed(cmd, floorIndexCount, 1, floorFirstIndex, 0, 0);
    vkCmdEndRendering(cmd);

    barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, depthStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
}

}

namespace application {
void shutdown() {
    const auto& c = graphics::internal::context;
    vkDeviceWaitIdle(c.device);
    vkDestroyPipeline(c.device, pipeline, nullptr);
    vkDestroyPipeline(c.device, wirePipeline, nullptr);
    vkDestroyPipeline(c.device, shadowPipeline, nullptr);
    vkDestroyPipelineLayout(c.device, pipelineLayout, nullptr);
    vkDestroyDescriptorPool(c.device, descriptorPool, nullptr);
    vkDestroyDescriptorSetLayout(c.device, descriptorLayout, nullptr);
    vkDestroySampler(c.device, shadowSampler, nullptr);
    vkDestroyImageView(c.device, shadowView, nullptr);
    if (shadowImage) vmaDestroyImage(c.allocator, shadowImage, shadowAllocation);
    vkDestroySampler(c.device, textureSampler, nullptr);
    vkDestroyImageView(c.device, textureView, nullptr);
    if (texture) vmaDestroyImage(c.allocator, texture, textureAllocation);
    vkDestroyCommandPool(c.device, uploadPool, nullptr);
    if (indices) vmaDestroyBuffer(c.allocator, indices, indicesAllocation);
    if (uniform) vmaDestroyBuffer(c.allocator, uniform, uniformAllocation);
    if (vertices) vmaDestroyBuffer(c.allocator, vertices, verticesAllocation);
}
bool initialize() {
    const auto& c = graphics::internal::context;
    VkShaderModule vert{}, frag{}, shadowVert{};
    try {
        VkCommandPoolCreateInfo uploadInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        uploadInfo.queueFamilyIndex = c.graphics_queue_index; uploadInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        check(vkCreateCommandPool(c.device, &uploadInfo, nullptr, &uploadPool));
        std::vector<Vertex> data;
        std::vector<uint32_t> indexData;
        const auto mesh = geometry::truncatedTetrahedron();
        for (const auto& face : mesh.faces) {
            Vec3 center{};
            for (int i : face.vertices) center = center + mesh.vertices[i];
            center = center * (1.0f / face.vertices.size());
            const Vec3 u = geometry::normalized(mesh.vertices[face.vertices[0]] - center);
            const Vec3 v = geometry::cross(face.normal, u);
            const float diameter = 2 * std::sqrt(geometry::dot(mesh.vertices[face.vertices[0]] - center, mesh.vertices[face.vertices[0]] - center));
            const uint32_t first = static_cast<uint32_t>(data.size());
            for (int i : face.vertices) {
                const Vec3 p = mesh.vertices[i], local = p - center;
                data.push_back({p, face.normal, face.vertices.size() == 3 ? 1.0f : 0.0f,
                    {0.5f + geometry::dot(local, u) / diameter, 0.5f - geometry::dot(local, v) / diameter}});
            }
            for (uint32_t i = 1; i + 1 < face.vertices.size(); ++i)
                indexData.insert(indexData.end(), {first, first + i, first + i + 1});
        }
        indexCount = static_cast<uint32_t>(indexData.size());
        const uint32_t edgeBase = static_cast<uint32_t>(data.size());
        for (const auto& p : mesh.vertices) data.push_back({p, {}, 0, {0, 0}});
        for (const auto& edge : mesh.edges)
            indexData.insert(indexData.end(), {edgeBase + uint32_t(edge[0]), edgeBase + uint32_t(edge[1])});
        edgeIndexCount = static_cast<uint32_t>(indexData.size()) - indexCount;
        floorFirstIndex = static_cast<uint32_t>(indexData.size());
        const uint32_t floorBase = static_cast<uint32_t>(data.size());
        constexpr float floorHeight = -1.15f, floorHalfWidth = 4.0f;
        const Vec3 floorCorners[] = {
            {-floorHalfWidth, floorHeight, -floorHalfWidth},
            {-floorHalfWidth, floorHeight,  floorHalfWidth},
            { floorHalfWidth, floorHeight,  floorHalfWidth},
            { floorHalfWidth, floorHeight, -floorHalfWidth},
        };
        for (Vec3 point : floorCorners) data.push_back({point, {0, 1, 0}, 0, {0, 0}});
        indexData.insert(indexData.end(), {floorBase, floorBase + 1, floorBase + 2,
                                           floorBase, floorBase + 2, floorBase + 3});
        deviceBuffer(data.data(), data.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices, verticesAllocation);
        deviceBuffer(indexData.data(), indexData.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices, indicesAllocation);
        createTexture();
        createShadowMap();
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(c.physical_device, &properties);
        const VkDeviceSize alignment = properties.limits.minUniformBufferOffsetAlignment;
        uniformStride = (sizeof(Scene) + alignment - 1) / alignment * alignment;
        createBuffer(2 * uniformStride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniform, uniformAllocation, &uniformMapped);
        VkDescriptorSetLayoutBinding bindings[] = {
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layout.bindingCount = 3; layout.pBindings = bindings;
        check(vkCreateDescriptorSetLayout(c.device, &layout, nullptr, &descriptorLayout));
        VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = 1; pool.poolSizeCount = 2; pool.pPoolSizes = poolSizes;
        check(vkCreateDescriptorPool(c.device, &pool, nullptr, &descriptorPool));
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = descriptorPool; allocate.descriptorSetCount = 1; allocate.pSetLayouts = &descriptorLayout;
        check(vkAllocateDescriptorSets(c.device, &allocate, &descriptor));
        VkDescriptorBufferInfo bufferInfo{uniform, 0, sizeof(Scene)};
        VkDescriptorImageInfo imageInfo{textureSampler, textureView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo shadowInfo{shadowSampler, shadowView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[3]{};
        for (auto& write : writes) { write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; write.dstSet = descriptor; write.descriptorCount = 1; }
        writes[0].dstBinding = 0; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; writes[0].pBufferInfo = &bufferInfo;
        writes[1].dstBinding = 1; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[1].pImageInfo = &imageInfo;
        writes[2].dstBinding = 2; writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[2].pImageInfo = &shadowInfo;
        vkUpdateDescriptorSets(c.device, 3, writes, 0, nullptr);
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
                                                         {2, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, triangle)},
                                                         {3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)}};
        VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        input.vertexBindingDescriptionCount = 1; input.pVertexBindingDescriptions = &vertexBinding;
        input.vertexAttributeDescriptionCount = 4; input.pVertexAttributeDescriptions = attributes;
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
        VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS};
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
        shadowVert = loadShader("shadow.vert.spv");
        stages[0].module = shadowVert;
        input.vertexAttributeDescriptionCount = 1;
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        raster.depthBiasEnable = VK_TRUE;
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = VK_TRUE;
        dynamic.dynamicStateCount = 3;
        blend.attachmentCount = 0;
        blend.pAttachments = nullptr;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.depthAttachmentFormat = shadowFormat;
        info.stageCount = 1;
        info.renderPass = VK_NULL_HANDLE;
        info.pNext = &rendering;
        check(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &info, nullptr, &shadowPipeline));
        vkDestroyShaderModule(c.device, vert, nullptr); vkDestroyShaderModule(c.device, frag, nullptr);
        vkDestroyShaderModule(c.device, shadowVert, nullptr);
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Scene initialization failed: " << e.what() << '\n';
        vkDestroyShaderModule(c.device, vert, nullptr); vkDestroyShaderModule(c.device, frag, nullptr);
        vkDestroyShaderModule(c.device, shadowVert, nullptr);
        shutdown(); return false;
    }
}

void update([[maybe_unused]] double time) {
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({350, 680}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Lab 4 - Shadow mapping");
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
    if (ImGui::CollapsingHeader("Shadow map", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SliderFloat("Projection width", &shadowWidth, 2.0f, 24.0f, "%.1f units");
        ImGui::Text("Coverage: %.1f x %.1f units", shadowWidth, shadowWidth);
        ImGui::SliderFloat("Depth bias", &shadowDepthBias, 0.0f, 64.0f);
        ImGui::SliderFloat("Slope-scaled bias", &shadowSlopeBias, 0.0f, 4.0f);
    }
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
        ImGui::TextUnformatted("Texture: albedo.png (one shared texture)");
        ImGui::Checkbox("Texture albedo", &textured);
        ImGui::Checkbox("Separate face colors", &faceColors);
        ImGui::TextWrapped("Face colors and albedo tint apply when Texture albedo is off.");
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
    scene.lightViewProjection = lightViewProjection(
        {scene.lightDirection.x, scene.lightDirection.y, scene.lightDirection.z});
    scene.lightColor = lightColor; scene.ambient = ambient; scene.albedo = albedo; scene.albedo.w = textured ? 1.0f : 0.0f; scene.specular = specular;
    scene.options = {perspective ? 1.0f : 0.0f, zoom, faceColors ? 1.0f : 0.0f, wireframe ? 1.0f : 0.0f};
    Scene floor = scene;
    floor.model = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    floor.albedo = {0.38f, 0.43f, 0.50f, 0};
    floor.specular = {0, 0, 0, 1};
    floor.options.z = floor.options.w = 0;
    std::memcpy(uniformMapped, &scene, sizeof(scene));
    std::memcpy(static_cast<char*>(uniformMapped) + uniformStride, &floor, sizeof(floor));
    check(vmaFlushAllocation(c.allocator, uniformAllocation, 0, VK_WHOLE_SIZE));
    check(vkResetCommandBuffer(fd.command_buffer, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(fd.command_buffer, &begin));
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &vertices, &offset);
    vkCmdBindIndexBuffer(fd.command_buffer, indices, 0, VK_INDEX_TYPE_UINT32);
    renderShadowMap(fd.command_buffer);

    const VkClearValue clears[] = {{.color = {{0.025f, 0.035f, 0.055f, 1}}}, {.depthStencil = {1, 0}}};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = c.render_pass; pass.framebuffer = fd.framebuffer;
    pass.renderArea.extent = c.swapchain_extent; pass.clearValueCount = 2; pass.pClearValues = clears;
    vkCmdBeginRenderPass(fd.command_buffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0, 0, static_cast<float>(c.swapchain_extent.width), static_cast<float>(c.swapchain_extent.height), 0, 1};
    VkRect2D scissor{{0, 0}, c.swapchain_extent};
    vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);
    vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    bindScene(fd.command_buffer, static_cast<uint32_t>(uniformStride));
    vkCmdDrawIndexed(fd.command_buffer, floorIndexCount, 1, floorFirstIndex, 0, 0);
    if (wireframe)
        vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, wirePipeline);
    bindScene(fd.command_buffer, 0);
    vkCmdDrawIndexed(fd.command_buffer, wireframe ? edgeIndexCount : indexCount, 1, wireframe ? indexCount : 0, 0, 0);
    vkCmdEndRenderPass(fd.command_buffer);
    check(vkEndCommandBuffer(fd.command_buffer));
}
} 
