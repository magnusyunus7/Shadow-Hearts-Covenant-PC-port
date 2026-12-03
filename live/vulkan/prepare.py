from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parent

def once(src, old, new):
    assert src.count(old) == 1, old
    return src.replace(old, new, 1)

header = (root/'game/gpu_replay.h').read_text()
header = once(header, '#include <optional>', '#include <optional>\n#include <span>')
header = once(header, 'void submitGpuSprite(const SpriteDraw& draw);',
'''inline constexpr size_t kGpuSpriteBatchLimit = 32;
void submitGpuSprites(std::span<const SpriteDraw> draws);
void submitGpuSprite(const SpriteDraw& draw);
uint64_t gpuSubmissionCount();''')
(here/'gpu_replay.h').write_text(header)

shader = (root/'textured/sprite.hlsl').read_text()
shader = once(shader, 'uint textureBlock, texturePitch, textureMode, textureAlpha, alphaTest;',
    'uint textureBlock, texturePitch, textureMode, textureAlpha, alphaTest;\n    uint coordinateWordOffset;')
shader = once(shader, '1048576 + 3 * id.x', 'draw.coordinateWordOffset + 3 * id.x')
shader = once(shader, '1048576 + 3 * (2048 + id.y)', 'draw.coordinateWordOffset + 3 * (2048 + id.y)')
(here/'sprite.hlsl').write_text(shader)

gpu = (root/'game/gpu_replay.cpp').read_text()
gpu = once(gpu, 'constexpr VkDeviceSize bufferSize = vramSize + 2 * axisBytes;',
'''constexpr VkDeviceSize tablesPerSprite = 2 * axisBytes;
constexpr VkDeviceSize bufferSize = vramSize + kGpuSpriteBatchLimit * tablesPerSprite;
struct SpriteDispatch {
    SpriteParams params;
    uint32_t coordinateWordOffset;
};
static_assert(sizeof(SpriteDispatch) == 20 * sizeof(uint32_t));''')
gpu = once(gpu, 'uint64_t draws{}, pixels{}, textured{};', 'uint64_t draws{}, pixels{}, textured{}, submissions{};')
gpu = once(gpu, 'void dispatch(const SpriteDraw& draw);', 'void dispatch(std::span<const SpriteDraw> batch);')
gpu = once(gpu, '0, sizeof(SpriteParams)};', '0, sizeof(SpriteDispatch)};')
head = gpu.index('void ReplayDevice::dispatch(')
tail = gpu.index('    auto host = vkInfo<VkMemoryBarrier>', head)
gpu = gpu[:head] + '''void ReplayDevice::dispatch(std::span<const SpriteDraw> batch)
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
''' + gpu[tail:]
gpu = once(gpu, '    ++draws;\n    pixels += static_cast<uint64_t>(params.width) * params.height;',
           '    ++submissions;\n    draws += batch.size();')
gpu = once(gpu, 'void stopGpuReplay() { active.reset(); }',
'''uint8_t* startGpuReplay(const char* shaderPath, uint32_t vendor)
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

void stopGpuReplay() { active.reset(); }''')
gpu = once(gpu, 'void submitGpuSprite(const SpriteDraw& draw)\n{\n    try {\n        active->dispatch(draw);',
           'void submitGpuSprites(std::span<const SpriteDraw> draws)\n{\n    try {\n        active->dispatch(draws);')
gpu = once(gpu, 'uint64_t gpuSpriteCount()',
'''void submitGpuSprite(const SpriteDraw& draw) { submitGpuSprites({&draw, 1}); }
uint64_t gpuSubmissionCount() { return active ? active->submissions : 0; }
uint64_t gpuSpriteCount()''')
gpu = once(gpu, 'active->dispatch(probe);', 'active->dispatch({&probe, 1});')
gpu = once(gpu, 'active->draws = active->pixels = active->textured = 0;',
           'active->draws = active->pixels = active->textured = active->submissions = 0;')
gpu = once(gpu, 'textured=%llu pixels=%llu submit_wait_s=%.6f\\n',
           'textured=%llu pixels=%llu submissions=%llu submit_wait_s=%.6f\\n')
gpu = once(gpu, 'static_cast<unsigned long long>(active->pixels), active->dispatchSeconds',
           'static_cast<unsigned long long>(active->pixels),\n        static_cast<unsigned long long>(active->submissions), active->dispatchSeconds')
(here/'gpu_replay.cpp').write_text(gpu)

gs = (root/'textured/gs_frontend.cpp').read_text()
gs = once(gs, '            std::deque<Command> batch;\n            for (;;)',
'''            std::deque<Command> batch;
            std::vector<SpriteDraw> gpuRun;
            gpuRun.reserve(kGpuSpriteBatchLimit);
            const auto flushGpu = [&] {
                if (gpuRun.empty())
                    return;
                std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                submitGpuSprites(gpuRun);
                gpuRun.clear();
            };
            const char* setting = std::getenv("PS2X_GS_VULKAN_BATCH");
            const size_t gpuLimit = setting && std::strcmp(setting, "0") == 0 ? 1 : kGpuSpriteBatchLimit;
            for (;;)''')
gs = once(gs, '''                        if (parallel && c.kind == Kind::Submit)
''','''                        auto sprite = parallel && c.kind == Kind::Submit && c.batch.vertexCount != 0u
                            ? prepareGpuSprite(c.batch) : std::nullopt;
                        if (sprite)
                        {
                            if (gpuRun.empty())
                                flushRun();
                            gpuRun.push_back(std::move(*sprite));
                            if (gpuRun.size() == gpuLimit)
                                flushGpu();
                            ++executed;
                            continue;
                        }
                        // Preserve order for every CPU draw, transfer, CLUT load and VBlank.
                        flushGpu();
                        if (parallel && c.kind == Kind::Submit)
''')
start = gs.index('                                if (const auto sprite = prepareGpuSprite(c.batch))')
stop = gs.index('                                else if (samplesOwnTarget(c.batch))', start)
gs = gs[:start] + gs[stop:].replace('else if (samplesOwnTarget(c.batch))','if (samplesOwnTarget(c.batch))',1)
gs = once(gs, "                flushRun(); // the run points into 'batch'", "                flushGpu();\n                flushRun(); // the run points into 'batch'")
(here/'gs_frontend.cpp').write_text(gs)

replay = (root/'textured/capture_hybrid.cpp').read_text()
replay = once(replay, 'pixels = 0, textures = 0;', 'pixels = 0, textures = 0, submissions = 0;')
replay = once(replay, '            textures += gpuTexturedCount();','            textures += gpuTexturedCount();\n            submissions += gpuSubmissionCount();')
replay = once(replay, '        textures = gpuTexturedCount();','        textures = gpuTexturedCount();\n        submissions = gpuSubmissionCount();')
replay = once(replay, 'pixels=%llu submit_wait_s=', 'pixels=%llu submissions=%llu submit_wait_s=')
replay = once(replay, 'draws,textures,pixels,dispatchSeconds', 'draws,textures,pixels,submissions,dispatchSeconds')
(here/'capture_hybrid.cpp').write_text(replay)
