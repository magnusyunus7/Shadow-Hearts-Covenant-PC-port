namespace shc_shatter
{
    constexpr uint32_t width = 512u;
    constexpr uint32_t height = 448u;
    constexpr uint32_t scratchBlock = 0x2a00u;
    constexpr uint32_t storeReturnPc = 0x3ea3a8u;
    thread_local std::vector<uint16_t> fieldFrame;

    void captureField(PS2Runtime *runtime, uint32_t sourceBlock)
    {
        fieldFrame.clear();
        if (!runtime || sourceBlock > 0x3fffu)
            return;

        fieldFrame.resize(width * height);
        auto &gs = runtime->gs();
        gs.refreshDisplaySnapshot();
        uint32_t size = 0;
        const uint8_t *snapshot = gs.lockDisplaySnapshot(size);
        if (snapshot && size == PS2_GS_VRAM_SIZE)
        {
            for (uint32_t y = 0; y < height; ++y)
            {
                for (uint32_t x = 0; x < width; ++x)
                {
                    // ReadCT24 uses the CT32 addressing tables and leaves VRAM intact.
                    const uint32_t rgb = GSMem::ReadCT24(const_cast<uint8_t *>(snapshot),
                                                         sourceBlock, width / 64u, x, y);
                    fieldFrame[y * width + x] = static_cast<uint16_t>(
                        0x8000u | ((rgb >> 3u) & 0x001fu) |
                        ((rgb >> 6u) & 0x03e0u) | ((rgb >> 9u) & 0x7c00u));
                }
            }
        }
        gs.unlockDisplaySnapshot();
        if (!snapshot || size != PS2_GS_VRAM_SIZE)
            fieldFrame.clear();
    }

    bool recoverBlankReadback(uint8_t *pixels, uint32_t copied)
    {
        const uint32_t expected = width * height * sizeof(uint16_t);
        const bool haveField = fieldFrame.size() == width * height;
        bool blank = true;
        for (uint32_t offset = 0; haveField && blank && offset + 1u < copied; offset += 2u)
            blank = (pixels[offset] | (pixels[offset + 1u] & 0x7fu)) == 0;
        const bool recovered = haveField && (copied < expected || blank);
        if (recovered)
            std::memcpy(pixels, fieldFrame.data(), expected);
        fieldFrame.clear();
        return recovered;
    }
}
