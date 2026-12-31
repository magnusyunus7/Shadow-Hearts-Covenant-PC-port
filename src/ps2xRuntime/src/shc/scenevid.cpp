// claude-scenevid: the game's small in-scene videos (a picture that moves inside a scene, such as Jeanne's memory in
// the Graveyard, GY_05_U). They are "ipum" files: intra-only pictures in the PS2 IPU's own layout, which the game's
// own player (0x245ED0) decodes with the IPU registers, one picture per call. The port has no IPU: nothing was ever
// written to the two picture buffers and the scene showed whatever memory they held (garbled). Here: the same
// player steps, with the picture decoded by FFmpeg's "ipu" decoder and turned into the IPU's RGB32 macroblocks.
// PS2X_SCENE_VIDEO=0 = the game's own code as before.
//
// Player object (a0): +0/+4 the two picture buffers, +8 the ipum file, +0xC width, +0x10 height, +0x1C pictures,
// +0x20 next picture, +0x24 playing, +0x28 loop, +0x670 started. a1 = the buffer to fill.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

void sub_00245ED0_0x245ed0(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime); // the game's own player step

namespace
{
    constexpr uint32_t kRam = 32u * 1024u * 1024u;

    struct Clip
    {
        uint32_t file = 0, size = 0, w = 0, h = 0, count = 0, sum = 0; // what the index below was made from
        std::vector<std::pair<uint32_t, uint32_t>> pictures;          // offset in the file, bytes (with the end code)
        AVCodecContext *codec = nullptr;
        AVFrame *frame = nullptr;
        AVPacket *packet = nullptr;
        bool usable = false;
    };
    std::mutex g_mutex;
    Clip g_clip;

    uint32_t load(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }

    // Finds the pictures of the file and opens the decoder; false = not a file this can play.
    bool openClip(const uint8_t *rdram, uint32_t file, uint32_t w, uint32_t h, uint32_t count)
    {
        const uint8_t *d = rdram + file;
        const uint32_t size = load(d + 4);
        // first and last bytes: a new clip loaded at the same place
        const bool inRam = uint64_t(file) + 8u + size <= kRam && size > 16u;
        const uint32_t sum = inRam ? load(d + 16) ^ load(d + 20) * 3u ^ load(d + size / 2u) * 5u ^ load(d + size - 16u) * 7u : 0u;
        Clip &c = g_clip;
        if (c.file == file && c.size == size && c.w == w && c.h == h && c.count == count && c.sum == sum)
            return c.usable;
        c.file = file; c.size = size; c.w = w; c.h = h; c.count = count; c.sum = sum;
        c.pictures.clear();
        c.usable = false;
        if (!inRam || std::memcmp(d, "ipum", 4) != 0 || w == 0u || h == 0u || w % 16u || h % 16u || w > 1024u || h > 1024u || !count)
        {
            std::fprintf(stderr, "[scene-video] file at %08x (%ux%u, %u pictures) not understood, left to the game's code\n", file, w, h, count);
            return false;
        }
        const uint32_t end = 8u + size; // the size field counts from byte 8
        uint32_t start = 16u;
        for (uint32_t i = 16u; i + 4u <= end && c.pictures.size() < count; ++i)
            if (d[i + 2] == 1u && d[i] == 0u && d[i + 1] == 0u && d[i + 3] == 0xB0u)
            {
                c.pictures.emplace_back(start, i + 4u - start);
                start = i + 4u;
                i += 3u;
            }
        avcodec_free_context(&c.codec);
        const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_IPU);
        c.codec = codec ? avcodec_alloc_context3(codec) : nullptr;
        if (!c.frame) c.frame = av_frame_alloc();
        if (!c.packet) c.packet = av_packet_alloc();
        if (c.codec)
        {
            c.codec->width = c.codec->coded_width = int(w);
            c.codec->height = c.codec->coded_height = int(h);
            c.codec->thread_count = 1;
        }
        c.usable = c.codec && c.frame && c.packet && c.pictures.size() == count && avcodec_open2(c.codec, codec, nullptr) == 0;
        std::fprintf(stderr, "[scene-video] %08x: %ux%u, %u pictures, %zu found%s\n", file, w, h, count, c.pictures.size(),
                     c.usable ? "" : ": cannot be played, left to the game's code");
        return c.usable;
    }

    uint8_t clampByte(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

    // The IPU's colour conversion (RGB32, alpha 0x80 as both thresholds are 0), one 16x16 macroblock after the other.
    void writeBlocks(const AVFrame *f, uint32_t w, uint32_t h, uint8_t *out)
    {
        for (uint32_t my = 0; my < h; my += 16u)
            for (uint32_t mx = 0; mx < w; mx += 16u)
                for (uint32_t y = my; y < my + 16u; ++y)
                {
                    const uint8_t *py = f->data[0] + ptrdiff_t(y) * f->linesize[0] + mx;
                    const uint8_t *pb = f->data[1] + ptrdiff_t(y / 2u) * f->linesize[1] + mx / 2u;
                    const uint8_t *pr = f->data[2] + ptrdiff_t(y / 2u) * f->linesize[2] + mx / 2u;
                    for (uint32_t x = 0; x < 16u; ++x, out += 4)
                    {
                        const int lum = (0x95 * std::max(0, int(py[x]) - 16)) >> 6;
                        const int cb = int(pb[x / 2u]) - 128, cr = int(pr[x / 2u]) - 128;
                        out[0] = clampByte((lum + ((0xCC * cr) >> 6) + 1) >> 1);
                        out[1] = clampByte((lum + ((-0x68 * cr) >> 6) + ((-0x32 * cb) >> 6) + 1) >> 1);
                        out[2] = clampByte((lum + ((0x102 * cb) >> 6) + 1) >> 1);
                        out[3] = 0x80u;
                    }
                }
    }

    bool decodePicture(const uint8_t *rdram, uint32_t index, uint8_t *out)
    {
        Clip &c = g_clip;
        if (index >= c.pictures.size())
            return false;
        const auto [at, bytes] = c.pictures[index];
        if (av_new_packet(c.packet, int(bytes)) < 0)
            return false;
        std::memcpy(c.packet->data, rdram + c.file + at, bytes);
        c.packet->flags |= AV_PKT_FLAG_KEY;
        int r = avcodec_send_packet(c.codec, c.packet);
        av_packet_unref(c.packet);
        if (r >= 0)
            r = avcodec_receive_frame(c.codec, c.frame);
        const bool ok = r >= 0 && c.frame->format == AV_PIX_FMT_YUV420P && c.frame->width >= int(c.w) && c.frame->height >= int(c.h);
        if (ok)
            writeBlocks(c.frame, c.w, c.h, out);
        if (r >= 0)
            av_frame_unref(c.frame);
        else
            avcodec_flush_buffers(c.codec);
        return ok;
    }

    void playerStep(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static const bool on = [] { const char *e = std::getenv("PS2X_SCENE_VIDEO"); return !(e && e[0] == '0'); }();
        const uint32_t obj = GPR_U32(ctx, 4) & 0x1FFFFFFu, which = GPR_U32(ctx, 5);
        std::lock_guard<std::mutex> lock(g_mutex);
        uint32_t f[11] = {};
        bool ok = on && which <= 1u && obj % 4u == 0u && obj + 0x674u <= kRam;
        if (ok)
            std::memcpy(f, rdram + obj, sizeof(f));
        const uint32_t dst = f[which & 1u] & 0x1FFFFFFu, other = f[(which & 1u) ^ 1u] & 0x1FFFFFFu, file = f[2] & 0x1FFFFFFu;
        const uint32_t w = f[3], h = f[4];
        ok = ok && w <= 1024u && h <= 1024u && file != 0u && file + 32u <= kRam;
        const uint32_t bytes = w * h * 4u;
        ok = ok && dst != 0u && other != 0u && uint64_t(dst) + bytes <= kRam && uint64_t(other) + bytes <= kRam && openClip(rdram, file, w, h, f[7]);
        if (!ok)
        {
            sub_00245ED0_0x245ed0(rdram, ctx, runtime);
            return;
        }
        ctx->pc = GPR_U32(ctx, 31);
        const auto store = [&](uint32_t at, uint32_t v) { std::memcpy(rdram + obj + at, &v, 4); };
        if (load(rdram + obj + 0x670u) == 0u)
            store(0x670u, 1u); // the first picture is decoded whether or not the clip is playing
        else if (f[9] == 0u)
        {
            std::memmove(rdram + dst, rdram + other, bytes); // stopped: keep showing the last picture
            return;
        }
        if (int32_t(f[8]) >= int32_t(f[7]))
            return;
        if (!decodePicture(rdram, f[8], rdram + dst))
        {
            static unsigned bad = 0;
            if (bad++ < 20u)
                std::fprintf(stderr, "[scene-video] picture %u of %08x could not be decoded, last one kept\n", f[8], file);
            std::memmove(rdram + dst, rdram + other, bytes);
        }
        store(0x20u, f[8] + 1u);
        if (f[8] + 1u >= f[7])
        {
            if (f[10] != 0u)
            {
                store(0x20u, 0u); // loop: start again
                store(0x670u, 0u);
            }
            else
                store(0x24u, 0u);
        }
    }

#ifndef SCENEVID_TEST
    void apply(PS2Runtime &runtime)
    {
        const bool a = runtime.replaceFunction(0x245ED0u, &playerStep);
        const char *e = std::getenv("PS2X_SCENE_VIDEO");
        std::fprintf(stderr, "[scene-video] videos inside scenes decoded: %s%s\n", a ? "on" : "FAILED",
                     e && e[0] == '0' ? " (off: PS2X_SCENE_VIDEO=0)" : "");
    }
#endif
}

#ifndef SCENEVID_TEST
PS2_REGISTER_GAME_OVERRIDE("shc scene video", "", 0u, 0u, &apply)
#endif
