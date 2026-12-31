struct Draw {
    uint x, y, width, height;
    uint framePage, depthPage, pitch, rgba;
    uint z, mask, alphaMode, alphaFix;
    uint flags, depthTest;
    uint textureBlock, texturePitch, textureMode, textureAlpha, alphaTest;
    uint coordinateWordOffset;
};

[[vk::push_constant]] ConstantBuffer<Draw> draw;
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> vram;

uint address(uint page, uint2 p, bool depth)
{
    uint bx = (p.x >> 3) & 7;
    uint by = (p.y >> 3) & 3;
    uint block = (bx & 1) | ((by & 1) << 1) | ((bx & 2) << 1)
               | ((by & 2) << 2) | ((bx & 4) << 2);
    if (depth) block ^= 24;
    uint column = (p.x & 1) | ((p.y & 1) << 1) | ((p.x & 6) << 1) | ((p.y & 6) << 3);
    return ((page + (p.y >> 5) * draw.pitch + (p.x >> 6)) * 2048 + block * 64 + column) & 0xfffff;
}

uint4 unpackRgba(uint c)
{
    return (c >> uint4(0, 8, 16, 24)) & 255;
}

uint4 texturePoint(uint2 p)
{
    uint color;
    const uint base = draw.textureBlock;
    bool alphaBit = false;
    if ((draw.textureMode & 8) != 0) {
        const uint bx = (p.x >> 4) & 3, by = (p.y >> 3) & 7;
        const uint block = (by & 1) | ((bx & 1) << 1) | ((by & 2) << 1) |
                           ((bx & 2) << 2) | ((by & 4) << 2);
        const uint column = ((p.x & 8) >> 3) | ((p.x & 1) << 1) | ((p.y & 1) << 2) |
                            ((p.x & 6) << 2) | ((p.y & 6) << 4);
        const uint addr = ((base >> 5) + (p.y >> 6) * draw.texturePitch + (p.x >> 6)) * 4096 +
                          ((base & 31) + block) * 128 + column;
        const uint halfword = (vram[(addr >> 1) & 0xfffff] >> ((addr & 1) * 16)) & 65535;
        alphaBit = (halfword & 0x8000) != 0;
        color = ((halfword & 31) << 3) | ((halfword & 992) << 6) | ((halfword & 31744) << 9);
    } else {
        const uint addr = address(base >> 5, p, false);
        // The color swizzle is shared with the framebuffer, but the texture can have a different pitch.
        const uint pageRow = p.y >> 5;
        color = vram[(addr + pageRow * (draw.texturePitch - draw.pitch) * 2048 + (base & 31) * 64) & 0xfffff];
        if ((draw.textureMode & 4) == 0) return unpackRgba(color);
    }
    color &= 0xffffff;
    const uint alpha = alphaBit ? (draw.textureAlpha >> 8) & 255 :
        ((draw.textureAlpha & 65536) != 0 && color == 0 ? 0 : draw.textureAlpha & 255);
    return unpackRgba(color | (alpha << 24));
}

uint4 sampleSprite(uint2 id)
{
    const uint x = draw.coordinateWordOffset + 3 * id.x;
    const uint y = draw.coordinateWordOffset + 3 * (2048 + id.y);
    const uint u0 = vram[x], v0 = vram[y];
    const uint4 c00 = texturePoint(uint2(u0, v0));
    if ((draw.textureMode & 2) == 0) return c00;
    const uint u1 = vram[x + 1], v1 = vram[y + 1];
    const float fx = asfloat(vram[x + 2]), fy = asfloat(vram[y + 2]);
    const float4 f00 = c00;
    const float4 f10 = texturePoint(uint2(u1, v0));
    const float4 f01 = texturePoint(uint2(u0, v1));
    const float4 f11 = texturePoint(uint2(u1, v1));
    precise float4 top = f00 + (f10 - f00) * fx;
    precise float4 bottom = f01 + (f11 - f01) * fx;
    precise float4 interpolated = top + (bottom - top) * fy;
    const float4 whole = floor(interpolated);
    return min(255, (uint4)whole + uint4(interpolated - whole >= 0.5));
}

uint shadeSprite(uint2 id)
{
    const uint4 texture = sampleSprite(id);
    const uint4 vertex = unpackRgba(draw.rgba);
    const bool tcc = (draw.textureMode & 16) != 0;
    const uint tfx = (draw.textureMode >> 5) & 3;
    uint4 channels = uint4(texture.rgb, tcc ? texture.a : vertex.a);
    if (tfx != 1)
        channels.rgb = min(255, ((texture.rgb * vertex.rgb) >> 7) + (tfx >= 2 ? vertex.a : 0));
    if (tcc && tfx == 0) channels.a = min(255, (texture.a * vertex.a) >> 7);
    if (tcc && tfx == 2) channels.a = min(255, texture.a + vertex.a);
    return channels.r | (channels.g << 8) | (channels.b << 16) | (channels.a << 24);
}

bool alphaPass(uint alpha)
{
    if ((draw.alphaTest & 1) == 0) return true;
    const uint ref = (draw.alphaTest >> 4) & 255;
    switch ((draw.alphaTest >> 1) & 7) {
    case 0: return false;
    case 1: return true;
    case 2: return alpha < ref;
    case 3: return alpha <= ref;
    case 4: return alpha == ref;
    case 5: return alpha >= ref;
    case 6: return alpha > ref;
    default: return alpha != ref;
    }
}

int selectColor(uint selector, int source, int dest)
{
    return selector == 0 ? source : selector == 1 ? dest : 0;
}

[numthreads(16, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= draw.width || id.y >= draw.height) return;
    const uint2 p = uint2(draw.x, draw.y) + id.xy;
    const uint frameAddress = address(draw.framePage, p, false);
    const uint oldColor = vram[frameAddress];
    if ((draw.flags & 32) != 0 && ((oldColor >> 31) != ((draw.flags >> 6) & 1))) return;

    const bool depth24 = (draw.flags & 16) != 0;
    const uint depthAddress = address(draw.depthPage, p, true);
    if (draw.depthTest >= 2) {
        const uint oldDepth = vram[depthAddress] & (depth24 ? 0xffffff : 0xffffffff);
        if (draw.z < oldDepth || (draw.depthTest == 3 && draw.z == oldDepth)) return;
    }

    uint flags = draw.flags;
    uint mask = draw.mask;
    uint color = draw.rgba;
    if ((draw.textureMode & 1) != 0) {
        color = shadeSprite(id.xy);
        if (!alphaPass(color >> 24)) {
            const uint failure = (draw.alphaTest >> 12) & 3;
            if (failure == 0) return;
            if (failure == 1 || failure == 3) flags &= ~2;
            if (failure == 2) flags &= ~1;
            if (failure == 3 && (flags & 8) == 0) {
                mask |= 0xff000000;
                flags &= ~128;
            }
        }
        if ((draw.textureMode & 128) != 0 && (color & 0x80000000) == 0)
            flags &= ~4;
    }

    if ((flags & 1) != 0) {
        uint pixel = color;
        if ((flags & 4) != 0) {
            const uint mode = draw.alphaMode;
            const uint csel = (mode >> 4) & 3;
            const int factor = csel == 0 ? (color >> 24) : csel == 1
                             ? ((flags & 8) != 0 ? 128 : oldColor >> 24) : draw.alphaFix;
            pixel &= 0xff000000;
            [unroll] for (uint shift = 0; shift < 24; shift += 8) {
                const int src = (color >> shift) & 255;
                const int dst = (oldColor >> shift) & 255;
                const int a = selectColor(mode & 3, src, dst);
                const int b = selectColor((mode >> 2) & 3, src, dst);
                const int d = selectColor(mode >> 6, src, dst);
                pixel |= uint(clamp(((a - b) * factor >> 7) + d, 0, 255)) << shift;
            }
        }
        if ((flags & 128) != 0) pixel |= 0x80000000;
        vram[frameAddress] = (pixel & ~mask) | (oldColor & mask);
    }

    if ((flags & 2) != 0) {
        const uint z = depth24 ? ((vram[depthAddress] & 0xff000000) | (draw.z & 0xffffff)) : draw.z;
        vram[depthAddress] = z;
    }
}
