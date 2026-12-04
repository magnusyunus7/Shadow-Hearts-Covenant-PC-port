
    // claude-gsraster: fast path for 32-bit-layout frame/Z buffers (see
    // fastras::drawSpriteFast); PS2X_GS_FASTRAST=0 = this function as before.
    if (m_vram && fastras::formatsSupported(batch.state) && fastras::enabled())
    {
        const GSDrawState &fs = batch.state;
        const auto &ftex = fs.context.tex0;
        uint32_t *const paletteColors = t_paletteColors.data();
        uint64_t *const paletteValid = t_paletteValid.data();
        auto palette = [this, &fs, &ftex, paletteColors, paletteValid](uint8_t index) [[msvc::forceinline]] -> uint32_t
        {
            const uint64_t bit = 1ull << (index & 63u);
            uint64_t &valid = paletteValid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                paletteColors[index] = LookupCLUT(fs, index, ftex.cpsm, ftex.csm, ftex.csa, ftex.psm);
                valid |= bit;
            }
            return paletteColors[index];
        };
        auto genericSample = [this, &fs](float s, float t, float q, uint16_t u, uint16_t v) -> uint32_t
        {
            return SampleTexture(fs, s, t, q, u, v);
        };
        if (!t_textureCache && t_rowCount == 1u && fastras::drawSerialSpriteParallel(batch, m_vram, m_texturePageCache))
            return;
        fastras::drawSpriteFast(batch, m_vram, t_textureCache ? nullptr : &m_texturePageCache, palette, genericSample);
        return;
    }

