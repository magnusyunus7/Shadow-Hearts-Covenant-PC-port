// claude-gamefast: the guest heap as a sorted list of free blocks plus the size of each allocated block by address.
// Same answers as the one list of all blocks in ps2_runtime.cpp (first fit by address, neighbours merged on free),
// but a malloc only looks at free blocks and nothing moves when a block is split.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <smmintrin.h>
#include <vector>

struct GuestHeapIndex
{
    std::vector<uint32_t> freeAddr, freeSize; // sorted by address, no two touching
    std::vector<uint32_t> sizeAt;             // [address / 16] = size of the allocated block that starts there, else 0

    void reset(uint32_t base, uint32_t limit, uint32_t ramSize)
    {
        freeAddr.clear();
        freeSize.clear();
        sizeAt.assign(ramSize / 16u + 1u, 0u);
        if (limit > base)
        {
            freeAddr.push_back(base);
            freeSize.push_back(limit - base);
        }
    }

    uint32_t sizeOf(uint32_t addr) const { return (addr & 15u) == 0u && addr / 16u < sizeAt.size() ? sizeAt[addr / 16u] : 0u; }

    // First index >= i whose block is at least `need` bytes, or the count.
    size_t nextFit(size_t i, uint32_t need) const
    {
        const uint32_t *s = freeSize.data();
        const size_t n = freeSize.size();
        const __m128i k = _mm_set1_epi32(static_cast<int>(need));
        for (; i + 4u <= n; i += 4u)
        {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + i));
            const int m = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_max_epu32(v, k), v)));
            if (m != 0)
                return i + ((m & 1) ? 0u : (m & 2) ? 1u : (m & 4) ? 2u : 3u);
        }
        for (; i < n; ++i)
            if (s[i] >= need)
                return i;
        return n;
    }

    // size: a multiple of 16; alignment: a power of two >= 16. 0 = no room.
    uint32_t alloc(uint32_t size, uint32_t alignment)
    {
        for (size_t i = nextFit(0u, size); i < freeAddr.size(); i = nextFit(i + 1u, size))
        {
            const uint32_t at = freeAddr[i];
            const uint64_t end = static_cast<uint64_t>(at) + freeSize[i];
            const uint64_t start = (static_cast<uint64_t>(at) + alignment - 1u) & ~static_cast<uint64_t>(alignment - 1u);
            if (start + size > end)
                continue;
            const uint32_t addr = static_cast<uint32_t>(start), prefix = addr - at;
            const uint32_t suffix = static_cast<uint32_t>(end - (start + size));
            if (prefix == 0u && suffix != 0u)
            {
                freeAddr[i] = addr + size;
                freeSize[i] = suffix;
            }
            else if (prefix == 0u)
                eraseFree(i);
            else
            {
                freeSize[i] = prefix;
                if (suffix != 0u)
                    insertFree(i + 1u, addr + size, suffix);
            }
            sizeAt[addr / 16u] = size;
            return addr;
        }
        return 0u;
    }

    void free(uint32_t addr)
    {
        const uint32_t size = sizeOf(addr);
        if (size == 0u)
            return;
        sizeAt[addr / 16u] = 0u;
        give(addr, size);
    }

    // The realloc cases that keep the address. false = it has to move.
    bool resize(uint32_t addr, uint32_t size)
    {
        const uint32_t old = sizeOf(addr);
        if (size <= old)
        {
            if (size < old)
            {
                sizeAt[addr / 16u] = size;
                give(addr + size, old - size);
            }
            return true;
        }
        const size_t i = lower(addr + old);
        if (i == freeAddr.size() || freeAddr[i] != addr + old || static_cast<uint64_t>(old) + freeSize[i] < size)
            return false;
        const uint32_t extra = size - old;
        sizeAt[addr / 16u] = size;
        if (freeSize[i] == extra)
            eraseFree(i);
        else
        {
            freeAddr[i] += extra;
            freeSize[i] -= extra;
        }
        return true;
    }

private:
    size_t lower(uint32_t addr) const { return static_cast<size_t>(std::lower_bound(freeAddr.begin(), freeAddr.end(), addr) - freeAddr.begin()); }
    void eraseFree(size_t i)
    {
        freeAddr.erase(freeAddr.begin() + static_cast<std::ptrdiff_t>(i));
        freeSize.erase(freeSize.begin() + static_cast<std::ptrdiff_t>(i));
    }
    void insertFree(size_t i, uint32_t addr, uint32_t size)
    {
        freeAddr.insert(freeAddr.begin() + static_cast<std::ptrdiff_t>(i), addr);
        freeSize.insert(freeSize.begin() + static_cast<std::ptrdiff_t>(i), size);
    }
    void give(uint32_t addr, uint32_t size)
    {
        const size_t i = lower(addr);
        const bool next = i < freeAddr.size() && addr + size == freeAddr[i];
        const bool prev = i > 0u && freeAddr[i - 1u] + freeSize[i - 1u] == addr;
        if (prev && next)
        {
            freeSize[i - 1u] += size + freeSize[i];
            eraseFree(i);
        }
        else if (prev)
            freeSize[i - 1u] += size;
        else if (next)
        {
            freeAddr[i] = addr;
            freeSize[i] += size;
        }
        else
            insertFree(i, addr, size);
    }
};
