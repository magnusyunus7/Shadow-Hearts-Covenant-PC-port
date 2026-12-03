#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

struct SpriteParams {
    uint32_t x, y, width, height;
    uint32_t framePage, depthPage, pitch, rgba;
    uint32_t z, mask, alphaMode, alphaFix;
    uint32_t flags, depthTest;
    uint32_t textureBlock, texturePitch, textureMode, textureAlpha, alphaTest;
};

struct TextureCoordinate {
    uint32_t first, second;
    float fraction;
};

struct SpriteDraw {
    SpriteParams params;
    std::vector<TextureCoordinate> u, v;
};

uint8_t* startGpuReplay(const char* shaderPath, uint32_t vendor);
void stopGpuReplay();
bool usingGpuReplay();
inline constexpr size_t kGpuSpriteBatchLimit = 32;
void submitGpuSprites(std::span<const SpriteDraw> draws);
void submitGpuSprite(const SpriteDraw& draw);
uint64_t gpuSubmissionCount();
uint64_t gpuSpriteCount();
uint64_t gpuPixelCount();
double gpuDispatchSeconds();
uint8_t* gpuReplayVram();
uint64_t gpuTexturedCount();
struct GSPrimitiveBatch;
std::optional<SpriteDraw> prepareGpuSprite(const GSPrimitiveBatch& batch);
