void GSCpuBackend::UploadImage(const uint8_t *data, uint32_t sizeBytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!data || sizeBytes == 0u || !m_vram || m_transferState.direction != 0u)
        return;
    if (m_transfer.trxreg.rrw == 0u || m_transfer.trxreg.rrh == 0u || m_transferState.totalPixels == 0u)
        return;

    const uint32_t dbp = m_transfer.bitbltbuf.dbp;
    const uint32_t dbw = std::max<uint32_t>(m_transfer.bitbltbuf.dbw, 1u);
    const uint8_t dpsm = m_transfer.bitbltbuf.dpsm;
    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t dsax = m_transfer.trxpos.dsax;
    const uint32_t rowEnd = dsax + rrw;
    uint32_t offset = 0u;

    auto advancePixel = [&](uint32_t count)
    {
        const uint32_t totalPixels = m_transferState.totalPixels;
        m_transferState.copiedPixels =
            std::min<uint32_t>(totalPixels, m_transferState.copiedPixels + count);

        if (m_transferState.copiedPixels >= totalPixels)
        {
            m_transferState.direction = 3u;
            m_transferState.totalPixels = 0u;
            return;
        }

        // The upload cursor advances at most two pixels at a time.
        m_transferState.x += count;
        while (m_transferState.x >= rowEnd)
        {
            m_transferState.x -= rrw;
            ++m_transferState.y;
        }
    };

    // claude-gsraster: the formats stored in 32-bit pages (CT32/24, Z32/24 and
    // the H palette formats) are written with the swizzle computed here instead
    // of through the per-pixel write function; T8H and CT32/Z32 rows are
    // copied a row segment at a time. Same bytes, same cursor updates.
    const fastras::PageTable32 *fastTable = nullptr;
    if (fastras::enabled())
    {
        switch (dpsm)
        {
        case GS_PSM_CT32:
        case GS_PSM_CT24:
        case GS_PSM_T8H:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
            fastTable = &fastras::g_pageC32;
            break;
        case GS_PSM_Z32:
        case GS_PSM_Z24:
            fastTable = &fastras::g_pageZ32;
            break;
        default:
            break;
        }
    }
    if (!fastTable)
    {
        // Unchanged path.
        while (offset < sizeBytes && m_transferState.direction == 0u)
        {
            switch (dpsm)
            {
            case GS_PSM_CT32:
            case GS_PSM_Z32:
            {
                if (sizeBytes - offset < 4u)
                    return;
                uint32_t value = 0u;
                std::memcpy(&value, data + offset, sizeof(value));
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
                offset += 4u;
                advancePixel(1u);
                break;
            }
            case GS_PSM_CT24:
            case GS_PSM_Z24:
            {
                if (sizeBytes - offset < 3u)
                    return;
                const uint32_t value = static_cast<uint32_t>(data[offset]) |
                                       (static_cast<uint32_t>(data[offset + 1u]) << 8u) |
                                       (static_cast<uint32_t>(data[offset + 2u]) << 16u);
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
                offset += 3u;
                advancePixel(1u);
                break;
            }
            case GS_PSM_CT16:
            case GS_PSM_CT16S:
            case GS_PSM_Z16:
            case GS_PSM_Z16S:
            {
                if (sizeBytes - offset < 2u)
                    return;
                uint16_t value = 0u;
                std::memcpy(&value, data + offset, sizeof(value));
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
                offset += 2u;
                advancePixel(1u);
                break;
            }
            case GS_PSM_T8:
            case GS_PSM_T8H:
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, data[offset++]);
                advancePixel(1u);
                break;
            case GS_PSM_T4:
            case GS_PSM_T4HL:
            case GS_PSM_T4HH:
            {
                const uint8_t packed = data[offset++];
                const uint32_t firstPixel = m_transferState.copiedPixels;
                const uint32_t x = m_transferState.x;
                const uint32_t y = m_transferState.y;
                WriteVramUnlocked(dpsm, dbp, dbw, x, y, packed & 0x0Fu);
                if (firstPixel + 1u < m_transferState.totalPixels)
                {
                    const bool wraps = x + 1u == rowEnd;
                    WriteVramUnlocked(dpsm, dbp, dbw, wraps ? dsax : x + 1u,
                                      y + static_cast<uint32_t>(wraps), packed >> 4u);
                }
                advancePixel(std::min<uint32_t>(2u, m_transferState.totalPixels - firstPixel));
                break;
            }
            default:
                return;
            }
        }
        return;
    }
    constexpr uint32_t kMask32 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
    constexpr uint32_t kMask8 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
    uint8_t *const vram = m_vram;
    auto writePixel = [&](uint32_t x, uint32_t y, uint32_t value) [[msvc::forceinline]]
    {
        if (!fastTable)
        {
            WriteVramUnlocked(dpsm, dbp, dbw, x, y, value);
            return;
        }
        const uint32_t pixel = fastras::row32(*fastTable, dbp, dbw, y).pixel(x);
        switch (dpsm)
        {
        case GS_PSM_CT32:
        case GS_PSM_Z32:
            fastras::store32(vram + ((pixel * 4u) & kMask32), value);
            break;
        case GS_PSM_CT24:
        case GS_PSM_Z24:
        {
            uint8_t *const p = vram + ((pixel * 4u) & kMask32);
            fastras::store32(p, (fastras::load32(p) & 0xFF000000u) | (value & 0x00FFFFFFu));
            break;
        }
        case GS_PSM_T8H:
            vram[(pixel * 4u + 3u) & kMask8] = static_cast<uint8_t>(value);
            break;
        case GS_PSM_T4HL:
        {
            uint8_t &b = vram[(pixel * 4u + 3u) & kMask8];
            b = static_cast<uint8_t>((b & ~0x0Fu) | (value & 0x0Fu));
            break;
        }
        case GS_PSM_T4HH:
        {
            uint8_t &b = vram[(pixel * 4u + 3u) & kMask8];
            b = static_cast<uint8_t>((b & ~(0x0Fu << 4u)) | ((value & 0x0Fu) << 4u));
            break;
        }
        default:
            break;
        }
    };
    // Pixels that can be written before the cursor wraps, short of the
    // transfer's last pixel (that one goes through the per-pixel path, so the
    // cursor ends exactly where it did before).
    auto segmentPixels = [&](uint32_t available) -> uint32_t
    {
        const uint32_t x = m_transferState.x;
        if (x >= rowEnd || m_transferState.copiedPixels + 1u >= m_transferState.totalPixels)
            return 0u;
        return std::min({rowEnd - x, m_transferState.totalPixels - m_transferState.copiedPixels - 1u, available});
    };

    while (offset < sizeBytes && m_transferState.direction == 0u)
    {
        switch (dpsm)
        {
        case GS_PSM_CT32:
        case GS_PSM_Z32:
        {
            if (sizeBytes - offset < 4u)
                return;
            if (fastTable)
            {
                const uint32_t n = segmentPixels((sizeBytes - offset) / 4u);
                if (n != 0u)
                {
                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    const uint32_t x = m_transferState.x;
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        uint32_t value;
                        std::memcpy(&value, data + offset + i * 4u, sizeof(value));
                        fastras::store32(vram + row.byteAddr(x + i), value);
                    }
                    offset += n * 4u;
                    advancePixel(n);
                    break;
                }
            }
            uint32_t value = 0u;
            std::memcpy(&value, data + offset, sizeof(value));
            writePixel(m_transferState.x, m_transferState.y, value);
            offset += 4u;
            advancePixel(1u);
            break;
        }
        case GS_PSM_CT24:
        case GS_PSM_Z24:
        {
            if (sizeBytes - offset < 3u)
                return;
            const uint32_t value = static_cast<uint32_t>(data[offset]) |
                                   (static_cast<uint32_t>(data[offset + 1u]) << 8u) |
                                   (static_cast<uint32_t>(data[offset + 2u]) << 16u);
            writePixel(m_transferState.x, m_transferState.y, value);
            offset += 3u;
            advancePixel(1u);
            break;
        }
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
        {
            if (sizeBytes - offset < 2u)
                return;
            uint16_t value = 0u;
            std::memcpy(&value, data + offset, sizeof(value));
            WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
            offset += 2u;
            advancePixel(1u);
            break;
        }
        case GS_PSM_T8:
        case GS_PSM_T8H:
        {
            if (fastTable)
            {
                const uint32_t n = segmentPixels(sizeBytes - offset);
                if (n != 0u)
                {
                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    const uint32_t x = m_transferState.x;
                    for (uint32_t i = 0; i < n; ++i)
                        vram[(row.pixel(x + i) * 4u + 3u) & kMask8] = data[offset + i];
                    offset += n;
                    advancePixel(n);
                    break;
                }
            }
            writePixel(m_transferState.x, m_transferState.y, data[offset++]);
            advancePixel(1u);
            break;
        }
        case GS_PSM_T4:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
        {
            if (dpsm != GS_PSM_T4)
            {
                // Whole bytes (two pixels each) that stay on this row.
                const uint32_t k = std::min(segmentPixels(2u * (sizeBytes - offset)) / 2u, sizeBytes - offset);
                if (k != 0u)
                {
                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    const uint32_t x = m_transferState.x;
                    const int shift = dpsm == GS_PSM_T4HH ? 4 : 0;
                    const uint8_t keep = static_cast<uint8_t>(~(0x0Fu << shift));
                    for (uint32_t i = 0; i < k; ++i)
                    {
                        const uint8_t packed = data[offset + i];
                        uint8_t &b0 = vram[(row.pixel(x + 2u * i) * 4u + 3u) & kMask8];
                        b0 = static_cast<uint8_t>((b0 & keep) | ((packed & 0x0Fu) << shift));
                        uint8_t &b1 = vram[(row.pixel(x + 2u * i + 1u) * 4u + 3u) & kMask8];
                        b1 = static_cast<uint8_t>((b1 & keep) | ((packed >> 4u) << shift));
                    }
                    offset += k;
                    advancePixel(2u * k);
                    break;
                }
            }
            const uint8_t packed = data[offset++];
            const uint32_t firstPixel = m_transferState.copiedPixels;
            const uint32_t x = m_transferState.x;
            const uint32_t y = m_transferState.y;
            writePixel(x, y, packed & 0x0Fu);
            if (firstPixel + 1u < m_transferState.totalPixels)
            {
                const bool wraps = x + 1u == rowEnd;
                writePixel(wraps ? dsax : x + 1u,
                           y + static_cast<uint32_t>(wraps), packed >> 4u);
            }
            advancePixel(std::min<uint32_t>(2u, m_transferState.totalPixels - firstPixel));
            break;
        }
        default:
            return;
        }
    }
}
