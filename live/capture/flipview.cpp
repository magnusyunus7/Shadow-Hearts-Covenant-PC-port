// Offline viewer for the F9 flip history of the capture build (claude-capture):
// reads <capture>.flips (GS VRAM at each display flip, oldest first) and <capture>.flips.txt
// (display registers per flip), writes the displayed frame of each flip as a PNG, and prints
// one line per flip with two scores that make a garbage frame stand out:
//   change = mean |RGB difference| to the previous flip (0-255)
//   noise  = per mille of pixels that differ strongly from both horizontal neighbours and
//            from the pixel above and below (isolated "confetti" pixels)
// usage: flipview <capture.bin.flips> <out_dir> [first] [last] [fbp]  (fbp: read this buffer instead of DISPFB's)
#include "runtime/gs/ps2_gs_psmct32.h"
#include "runtime/gs/ps2_gs_psmct16.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    uint32_t crcTable[256];

    void crcInit()
    {
        for (uint32_t n = 0; n < 256; ++n)
        {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crcTable[n] = c;
        }
    }

    uint32_t crc(const uint8_t *p, size_t n, uint32_t c = 0xFFFFFFFFu)
    {
        for (size_t i = 0; i < n; ++i)
            c = crcTable[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
        return c;
    }

    void put32(std::vector<uint8_t> &v, uint32_t x)
    {
        v.push_back(uint8_t(x >> 24));
        v.push_back(uint8_t(x >> 16));
        v.push_back(uint8_t(x >> 8));
        v.push_back(uint8_t(x));
    }

    void chunk(std::vector<uint8_t> &out, const char *type, const std::vector<uint8_t> &data)
    {
        put32(out, static_cast<uint32_t>(data.size()));
        const size_t start = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), data.begin(), data.end());
        put32(out, crc(out.data() + start, out.size() - start) ^ 0xFFFFFFFFu);
    }

    // RGB PNG with stored (uncompressed) deflate blocks: no zlib needed.
    bool writePng(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb)
    {
        std::vector<uint8_t> raw;
        raw.reserve(size_t(h) * (w * 3 + 1));
        for (int y = 0; y < h; ++y)
        {
            raw.push_back(0);
            raw.insert(raw.end(), rgb.begin() + size_t(y) * w * 3, rgb.begin() + size_t(y + 1) * w * 3);
        }
        std::vector<uint8_t> z = {0x78, 0x01};
        for (size_t pos = 0; pos < raw.size() || pos == 0;)
        {
            const size_t n = std::min<size_t>(65535, raw.size() - pos);
            const bool last = pos + n == raw.size();
            z.push_back(last ? 1 : 0);
            z.push_back(uint8_t(n));
            z.push_back(uint8_t(n >> 8));
            z.push_back(uint8_t(~n));
            z.push_back(uint8_t(~n >> 8));
            z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
            pos += n;
            if (last)
                break;
        }
        uint32_t a = 1, b = 0;
        for (uint8_t c : raw)
        {
            a = (a + c) % 65521u;
            b = (b + a) % 65521u;
        }
        put32(z, (b << 16) | a);
        std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        std::vector<uint8_t> ihdr;
        put32(ihdr, uint32_t(w));
        put32(ihdr, uint32_t(h));
        ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
        chunk(out, "IHDR", ihdr);
        chunk(out, "IDAT", z);
        chunk(out, "IEND", {});
        FILE *f = std::fopen(path.c_str(), "wb");
        if (!f)
            return false;
        std::fwrite(out.data(), 1, out.size(), f);
        std::fclose(f);
        return true;
    }

    struct FlipInfo
    {
        unsigned index = 0, frame = 0;
        uint64_t pmode = 0, dispfb1 = 0, display1 = 0, dispfb2 = 0, display2 = 0;
    };

    // Reads the displayed frame (one read circuit) out of a VRAM snapshot as RGB.
    void decode(const uint8_t *vram, uint64_t dispfb, uint64_t display, int &w, int &h, std::vector<uint8_t> &rgb,
                unsigned &psmOut)
    {
        const uint32_t fbp = uint32_t(dispfb & 0x1FF);
        const uint32_t fbw = uint32_t((dispfb >> 9) & 0x3F);
        const uint32_t psm = uint32_t((dispfb >> 15) & 0x1F);
        const uint32_t dbx = uint32_t((dispfb >> 32) & 0x7FF);
        const uint32_t dby = uint32_t((dispfb >> 43) & 0x7FF);
        const uint32_t magh = uint32_t((display >> 23) & 0xF);
        const uint32_t dw = uint32_t((display >> 32) & 0xFFF);
        const uint32_t dh = uint32_t((display >> 44) & 0x7FF);
        psmOut = psm;
        w = int(std::min<uint32_t>((dw + 1) / (magh + 1), std::max<uint32_t>(fbw, 1) * 64));
        h = int(std::min<uint32_t>(dh + 1, 1024));
        if (w <= 0 || h <= 0 || w > 2048)
            w = 640, h = 448;
        rgb.assign(size_t(w) * h * 3, 0);
        const uint32_t block = fbp * 32;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const uint32_t px = x + dbx, py = y + dby;
                uint8_t *o = &rgb[(size_t(y) * w + x) * 3];
                if (psm == 0 || psm == 1) // PSMCT32 / PSMCT24
                {
                    const uint32_t addr = GSPSMCT32::addrPSMCT32(block, fbw, px, py) & (4u * 1024 * 1024 - 1);
                    o[0] = vram[addr];
                    o[1] = vram[addr + 1];
                    o[2] = vram[addr + 2];
                }
                else // PSMCT16 / PSMCT16S
                {
                    const uint32_t addr = (psm == 0xA ? GSPSMCT16::addrPSMCT16S(block, fbw, px, py)
                                                      : GSPSMCT16::addrPSMCT16(block, fbw, px, py)) &
                                          (4u * 1024 * 1024 - 2);
                    const uint16_t v = uint16_t(vram[addr] | (vram[addr + 1] << 8));
                    o[0] = uint8_t((v & 31) << 3);
                    o[1] = uint8_t(((v >> 5) & 31) << 3);
                    o[2] = uint8_t(((v >> 10) & 31) << 3);
                }
            }
    }

    int dist(const uint8_t *a, const uint8_t *b)
    {
        return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: flipview <capture.bin.flips> <out_dir> [first] [last]\n");
        return 1;
    }
    crcInit();
    const std::string flipsPath = argv[1];
    const std::string outDir = argv[2];
    std::ifstream txt(flipsPath + ".txt");
    if (!txt)
    {
        std::fprintf(stderr, "cannot open %s.txt\n", flipsPath.c_str());
        return 2;
    }
    std::vector<FlipInfo> flips;
    for (std::string line; std::getline(txt, line);)
    {
        if (line.empty() || line[0] == '#')
            continue;
        std::istringstream in(line);
        FlipInfo f;
        in >> f.index >> f.frame >> std::hex >> f.pmode >> f.dispfb1 >> f.display1 >> f.dispfb2 >> f.display2;
        if (in)
            flips.push_back(f);
    }
    const unsigned first = argc > 3 ? unsigned(std::atoi(argv[3])) : 0u;
    const unsigned last = argc > 4 ? unsigned(std::atoi(argv[4])) : unsigned(flips.size()) - 1u;
    std::ifstream vf(flipsPath, std::ios::binary);
    std::vector<uint8_t> vram(4u * 1024 * 1024);
    std::vector<uint8_t> prev, rgb;
    int pw = 0, ph = 0;
    std::printf("flip frame  disp  fbp  psm  size      change  noise(per mille)\n");
    for (const FlipInfo &f : flips)
    {
        if (!vf.read(reinterpret_cast<char *>(vram.data()), vram.size()))
        {
            std::fprintf(stderr, "short .flips file at flip %u\n", f.index);
            return 3;
        }
        if (f.index < first || f.index > last)
            continue;
        // Read circuit 2 when only it is on, otherwise circuit 1 (what the game uses).
        const bool use2 = (f.pmode & 1u) == 0u && (f.pmode & 2u) != 0u;
        uint64_t dispfb = use2 ? f.dispfb2 : f.dispfb1;
        if (argc > 5)
            dispfb = (dispfb & ~uint64_t(0x1FF)) | (uint64_t(std::atoi(argv[5])) & 0x1FF);
        const uint64_t display = use2 ? f.display2 : f.display1;
        int w = 0, h = 0;
        unsigned psm = 0;
        decode(vram.data(), dispfb, display, w, h, rgb, psm);
        double change = -1.0;
        if (w == pw && h == ph && !prev.empty())
        {
            uint64_t sum = 0;
            for (size_t i = 0; i < rgb.size(); ++i)
                sum += uint64_t(std::abs(int(rgb[i]) - int(prev[i])));
            change = double(sum) / double(rgb.size());
        }
        uint64_t noisy = 0;
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x)
            {
                const uint8_t *c = &rgb[(size_t(y) * w + x) * 3];
                const int t = 120;
                if (dist(c, c - 3) > t && dist(c, c + 3) > t && dist(c, c - 3 * w) > t && dist(c, c + 3 * w) > t)
                    ++noisy;
            }
        const double noise = h > 2 && w > 2 ? 1000.0 * double(noisy) / double((w - 2) * (h - 2)) : 0.0;
        char name[64];
        std::snprintf(name, sizeof(name), "/flip%03u_f%u.png", f.index, f.frame);
        writePng(outDir + name, w, h, rgb);
        std::printf("%4u %6u  %s  %4u  %3u  %4dx%-4d %6.1f  %6.2f\n", f.index, f.frame, use2 ? "2" : "1",
                    unsigned(dispfb & 0x1FF), psm, w, h, change, noise);
        prev.swap(rgb);
        pw = w;
        ph = h;
    }
    return 0;
}
