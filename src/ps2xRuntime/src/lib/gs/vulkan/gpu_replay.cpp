#include "embedded_sprite.h"
#include "gpu_game.h"
#include <cstdlib>
#include <span>
#include "gpu_replay.h"
#include <vulkan/vulkan_core.h>
#define WIN32_LEAN_AND_MEAN // claude-robust: MessageBoxA
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <thread>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr VkDeviceSize vramSize = 4 * 1024 * 1024;
constexpr size_t maxAxis = 2048;
constexpr VkDeviceSize axisBytes = maxAxis * sizeof(TextureCoordinate);
constexpr VkDeviceSize tablesPerSprite = 2 * axisBytes;
constexpr VkDeviceSize bufferSize = vramSize + kGpuSpriteBatchLimit * tablesPerSprite;
struct SpriteDispatch {
    SpriteParams params;
    uint32_t coordinateWordOffset;
};
static_assert(sizeof(SpriteDispatch) == 20 * sizeof(uint32_t));
static_assert(sizeof(SpriteParams) == 19 * sizeof(uint32_t));
static_assert(sizeof(TextureCoordinate) == 3 * sizeof(uint32_t));

template<class T> T vkInfo(VkStructureType type)
{
    T info{};
    info.sType = type;
    return info;
}

void check(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " returned " + std::to_string(result));
}

struct ReplayDevice {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    void* mapped{};
    VkDescriptorSetLayout descriptorLayout{};
    VkDescriptorPool descriptorPool{};
    VkDescriptorSet descriptors{};
    VkPipelineLayout pipelineLayout{};
    VkShaderModule shader{};
    VkPipeline pipeline{};
    VkCommandPool pool{};
    VkCommandBuffer commands{};
    VkFence fence{};
    uint64_t draws{}, pixels{}, textured{}, submissions{};
    double dispatchSeconds{};

    void initialize(std::span<const uint32_t> spirv, uint32_t vendor);
    void dispatch(std::span<const SpriteDraw> batch);
    ~ReplayDevice();
};

void ReplayDevice::initialize(std::span<const uint32_t> spirv, uint32_t vendor)
{
    auto app = vkInfo<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.pApplicationName = "GS sprite capture prototype";
    app.apiVersion = VK_API_VERSION_1_1;
    auto instanceInfo = vkInfo<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    instanceInfo.pApplicationInfo = &app;
    check(vkCreateInstance(&instanceInfo, nullptr, &instance), "vkCreateInstance");

    uint32_t count = 0;
    check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "vkEnumeratePhysicalDevices");
    std::vector<VkPhysicalDevice> devices(count);
    check(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "vkEnumeratePhysicalDevices");
    for (const auto candidate : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);
        if (props.vendorID != vendor) continue;
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        for (uint32_t index = 0; index < familyCount; ++index) {
            if ((families[index].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0 || families[index].queueCount == 0)
                continue;
            fprintf(stderr, "Vulkan device %s\n", props.deviceName);
            physical = candidate;
            family = index;
            break;
        }
        if (physical) break;
    }
    if (!physical) throw std::runtime_error("No compute queue on requested Vulkan adapter");

    const float priority = 1.0f;
    auto queueInfo = vkInfo<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    queueInfo.queueFamilyIndex = family;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    auto deviceInfo = vkInfo<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    check(vkCreateDevice(physical, &deviceInfo, nullptr, &device), "vkCreateDevice");
    vkGetDeviceQueue(device, family, 0, &queue);

    auto bufferInfo = vkInfo<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bufferInfo.size = bufferSize;
    bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    check(vkCreateBuffer(device, &bufferInfo, nullptr, &buffer), "vkCreateBuffer");
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
    uint32_t selected = memoryProperties.memoryTypeCount;
    const uint32_t hostCoherent = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
        const auto flags = memoryProperties.memoryTypes[i].propertyFlags;
        if ((requirements.memoryTypeBits & (1u << i)) == 0 || (flags & hostCoherent) != hostCoherent) continue;
        selected = i;
        if ((flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0) break;
    }
    if (selected == memoryProperties.memoryTypeCount) throw std::runtime_error("No host-coherent VRAM buffer type");
    fprintf(stderr, "Mapped VRAM memory flags 0x%x\n", memoryProperties.memoryTypes[selected].propertyFlags);
    auto allocation = vkInfo<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = selected;
    check(vkAllocateMemory(device, &allocation, nullptr, &memory), "vkAllocateMemory");
    check(vkBindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory");
    check(vkMapMemory(device, memory, 0, bufferSize, 0, &mapped), "vkMapMemory");

    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    auto layout = vkInfo<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    layout.bindingCount = 1;
    layout.pBindings = &binding;
    check(vkCreateDescriptorSetLayout(device, &layout, nullptr, &descriptorLayout), "vkCreateDescriptorSetLayout");
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    auto descriptorPoolInfo = vkInfo<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    descriptorPoolInfo.maxSets = 1;
    descriptorPoolInfo.poolSizeCount = 1;
    descriptorPoolInfo.pPoolSizes = &poolSize;
    check(vkCreateDescriptorPool(device, &descriptorPoolInfo, nullptr, &descriptorPool), "vkCreateDescriptorPool");
    auto descriptorInfo = vkInfo<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    descriptorInfo.descriptorPool = descriptorPool;
    descriptorInfo.descriptorSetCount = 1;
    descriptorInfo.pSetLayouts = &descriptorLayout;
    check(vkAllocateDescriptorSets(device, &descriptorInfo, &descriptors), "vkAllocateDescriptorSets");
    const VkDescriptorBufferInfo descriptorBuffer{buffer, 0, bufferSize};
    auto descriptorWrite = vkInfo<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    descriptorWrite.dstSet = descriptors;
    descriptorWrite.descriptorCount = 1;
    descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    descriptorWrite.pBufferInfo = &descriptorBuffer;
    vkUpdateDescriptorSets(device, 1, &descriptorWrite, 0, nullptr);

    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SpriteDispatch)};
    auto pipelineLayoutInfo = vkInfo<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &descriptorLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &push;
    check(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout), "vkCreatePipelineLayout");
    auto shaderInfo = vkInfo<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    shaderInfo.codeSize = spirv.size_bytes();
    shaderInfo.pCode = spirv.data();
    check(vkCreateShaderModule(device, &shaderInfo, nullptr, &shader), "vkCreateShaderModule");
    auto compute = vkInfo<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
    compute.layout = pipelineLayout;
    compute.stage = vkInfo<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    compute.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    compute.stage.module = shader;
    compute.stage.pName = "main";
    check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &pipeline), "vkCreateComputePipelines");

    auto poolInfo = vkInfo<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = family;
    check(vkCreateCommandPool(device, &poolInfo, nullptr, &pool), "vkCreateCommandPool");
    auto commandInfo = vkInfo<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    commandInfo.commandPool = pool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(device, &commandInfo, &commands), "vkAllocateCommandBuffers");
    auto fenceInfo = vkInfo<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    check(vkCreateFence(device, &fenceInfo, nullptr, &fence), "vkCreateFence");
}

void ReplayDevice::dispatch(std::span<const SpriteDraw> batch)
{
    if (batch.empty() || batch.size() > kGpuSpriteBatchLimit)
        throw std::runtime_error("Invalid sprite batch size");
    const auto start = std::chrono::steady_clock::now();
    check(vkResetCommandBuffer(commands, 0), "vkResetCommandBuffer");
    auto begin = vkInfo<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &descriptors, 0, nullptr);

    for (size_t i = 0; i < batch.size(); ++i) {
        const auto& draw = batch[i];
        const auto& params = draw.params;
        const auto offset = vramSize + i * tablesPerSprite;
        if ((params.textureMode & 1u) != 0u) {
            if (draw.u.size() != params.width || draw.v.size() != params.height ||
                draw.u.size() > maxAxis || draw.v.size() > maxAxis)
                throw std::runtime_error("Invalid texture coordinate tables");
            auto* table = static_cast<uint8_t*>(mapped) + offset;
            std::memcpy(table, draw.u.data(), draw.u.size() * sizeof(TextureCoordinate));
            std::memcpy(table + axisBytes, draw.v.data(), draw.v.size() * sizeof(TextureCoordinate));
            ++textured;
        }
        if (i != 0) {
            // Later sprites can blend against, depth-test against or sample earlier writes.
            auto order = vkInfo<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
            order.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            order.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &order,
                                 0, nullptr, 0, nullptr);
        }
        const SpriteDispatch push{params, static_cast<uint32_t>(offset / sizeof(uint32_t))};
        vkCmdPushConstants(commands, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(commands, (params.width + 15) / 16, (params.height + 7) / 8, 1);
        pixels += static_cast<uint64_t>(params.width) * params.height;
    }
    auto host = vkInfo<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &host, 0, nullptr, 0, nullptr);
    check(vkEndCommandBuffer(commands), "vkEndCommandBuffer");
    check(vkResetFences(device, 1, &fence), "vkResetFences");
    auto submit = vkInfo<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    check(vkQueueSubmit(queue, 1, &submit, fence), "vkQueueSubmit");
    check(vkWaitForFences(device, 1, &fence, VK_TRUE, 10'000'000'000ull), "vkWaitForFences");
    ++submissions;
    draws += batch.size();
    dispatchSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

ReplayDevice::~ReplayDevice()
{
    if (device) {
        vkDeviceWaitIdle(device);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (shader) vkDestroyShaderModule(device, shader, nullptr);
        if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
        if (descriptorLayout) vkDestroyDescriptorSetLayout(device, descriptorLayout, nullptr);
        if (mapped) vkUnmapMemory(device, memory);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        vkDestroyDevice(device, nullptr);
    }
    if (instance) vkDestroyInstance(instance, nullptr);
}

std::unique_ptr<ReplayDevice> active;
}

uint8_t* startGpuReplay(std::span<const uint32_t> spirv, uint32_t vendor)
{
    auto candidate = std::make_unique<ReplayDevice>();
    candidate->initialize(spirv, vendor);
    active = std::move(candidate);
    return static_cast<uint8_t*>(active->mapped);
}
uint8_t* startGpuReplay(const char* shaderPath, uint32_t vendor)
{
    std::ifstream file(shaderPath, std::ios::binary | std::ios::ate);
    const auto bytes = static_cast<std::streamoff>(file.tellg());
    if (bytes <= 0 || bytes % sizeof(uint32_t) != 0)
        throw std::runtime_error("Could not read sprite shader");
    std::vector<uint32_t> spirv(static_cast<size_t>(bytes) / sizeof(uint32_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(spirv.data()), bytes))
        throw std::runtime_error("Could not read sprite shader");
    return startGpuReplay(spirv, vendor);
}

void stopGpuReplay() { active.reset(); }
bool usingGpuReplay() { return bool(active); }
namespace {
// claude-robust: a failed GPU draw ended the program with no word to the player (the window vanished).
// Now a "[fatal]" line on stderr and a message box first; the exit code stays 72. Only the first thread
// that fails reports; any other one waits for its exit. PS2X_ROBUST_OLD=1 = as before,
// PS2X_ERROR_BOX=0 = the line without the box.
bool robustEnvIs(const char* name, char value)
{
    const char* e = std::getenv(name);
    return e && e[0] == value;
}
[[noreturn]] void gpuFatalExit(const char* what)
{
    if (robustEnvIs("PS2X_ROBUST_OLD", '1'))
        std::quick_exit(72);
    static std::atomic<bool> reported{false};
    if (reported.exchange(true))
        for (;;)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    const char* log = std::getenv("SHC_RUN_LOG");
    const char* where = log && *log ? log : "the program's standard error output";
    std::fprintf(stderr, "[fatal] the graphics device failed (%s); the program ends (exit code 72). Log: %s\n", what, where);
    std::fflush(stderr);
    if (!robustEnvIs("PS2X_ERROR_BOX", '0')) {
        char text[1024];
        std::snprintf(text, sizeof(text),
                      "The graphics device (Vulkan) failed and the game has to close.\n\nError: %s\n\nDetails are in the log:\n%s",
                      what, where);
        MessageBoxA(nullptr, text, "Shadow Hearts Covenant - graphics error",
                    MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
    }
    std::quick_exit(72);
}
}

void submitGpuSprites(std::span<const SpriteDraw> draws)
{
    try {
        active->dispatch(draws);
        static auto last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (now-last >= std::chrono::seconds(5)) {
            reportExperimentalGpu();
            last = now;
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[gs:vulkan] draw failed: %s\n", error.what());
        std::fflush(stderr);
        gpuFatalExit(error.what()); // claude-robust
    }
}
void submitGpuSprite(const SpriteDraw& draw) { submitGpuSprites({&draw, 1}); }
uint64_t gpuSubmissionCount() { return active ? active->submissions : 0; }
uint64_t gpuSpriteCount() { return active ? active->draws : 0; }
uint64_t gpuPixelCount() { return active ? active->pixels : 0; }
double gpuDispatchSeconds() { return active ? active->dispatchSeconds : 0.0; }
uint8_t* gpuReplayVram() { return static_cast<uint8_t*>(active->mapped); }
uint64_t gpuTexturedCount() { return active ? active->textured : 0; }

uint8_t* acquireExperimentalVram()
{
    static const auto initialize = []() -> uint8_t* {
        const char* mode = std::getenv("PS2X_GS_VULKAN");
        if (!mode || std::strcmp(mode, "amd") != 0) return nullptr;
        try {
            auto* mapped = startGpuReplay(embeddedSprite, 0x1002u);
            auto* words = reinterpret_cast<uint32_t*>(mapped);
            words[0] = 0;
            words[1] = 0x4e3f2a19u;
            SpriteDraw probe{};
            probe.params.width = probe.params.height = probe.params.pitch = 1;
            probe.params.rgba = 0x92b2c3d4u;
            probe.params.flags = probe.params.depthTest = 1;
            active->dispatch({&probe, 1});
            if (words[0] != probe.params.rgba || words[1] != 0x4e3f2a19u)
                throw std::runtime_error("Vulkan sprite startup check differs");
            active->draws = active->pixels = active->textured = active->submissions = 0;
            active->dispatchSeconds = 0.0;
            std::fprintf(stderr, "[gs:vulkan] enabled on AMD; startup draw verified\n");
            return mapped;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "[gs:vulkan] startup failed; CPU renderer active: %s\n", error.what());
            stopGpuReplay();
            return nullptr;
        }
    }();
    return initialize;
}

bool isExperimentalVram(const uint8_t* ptr)
{
    return active && active->mapped == ptr;
}

void reportExperimentalGpu()
{
    if (active) std::fprintf(stderr, "[gs:vulkan] draws=%llu textured=%llu pixels=%llu submissions=%llu submit_wait_s=%.6f\n",
        static_cast<unsigned long long>(active->draws), static_cast<unsigned long long>(active->textured),
        static_cast<unsigned long long>(active->pixels),
        static_cast<unsigned long long>(active->submissions), active->dispatchSeconds);
}
