// The draw manager's lists, worked on directly in guest memory. Used by drawguard.cpp and by the offline test.
#pragma once
#include <cstdint>
#include <cstring>

namespace drawguard
{
    constexpr uint32_t kLayers = 16u, kNoLayer = 99u, kMaxNodes = 4096u;
    constexpr uint32_t kManager = 0x45A200u, kHeads = kManager + 0xCu, kCounts = kManager + 0x40E0u; // head = {first, -, -}
    constexpr uint32_t kHideOwner = 0x4479F0u - 0x7BF8u; // -> object whose +0xA8 is the task that hides layers 0..10
    constexpr uint32_t kHideVtable = 0x43BAD0u, kHideHeads = 0x18u, kHideLayers = 0xE0u, kHideState = 0xE4u;

    inline uint32_t get(const uint8_t *m, uint32_t a) { uint32_t v; std::memcpy(&v, m + (a & 0x1FFFFFCu), 4); return v; }
    inline void put(uint8_t *m, uint32_t a, uint32_t v) { std::memcpy(m + (a & 0x1FFFFFCu), &v, 4); }
    inline bool address(uint32_t a) { return a >= 0x100000u && a < 0x2000000u && (a & 3u) == 0u; }

    // The function 0x223790 would call for this object; 0 = none.
    inline uint32_t drawFunction(const uint8_t *m, uint32_t obj)
    {
        if (!address(obj)) return 0u;
        const uint32_t table = get(m, obj + 0x10u);
        if (!address(table)) return 0u;
        const uint32_t f = get(m, table + 0xCu);
        return address(f) ? f : 0u;
    }

    // Takes one node out as 0x223370 does, but leaves the object alone. "link" holds the node's address.
    // The node itself is not given back: 16 bytes lost each time, and nothing else can go wrong.
    inline void unlink(uint8_t *m, uint32_t link, uint32_t node, uint32_t layer)
    {
        const uint32_t next = get(m, node), prev = get(m, node + 4u);
        put(m, link, address(next) ? next : 0u);
        if (address(next)) put(m, next + 4u, prev);
        put(m, node, 0u);
        put(m, node + 4u, 0u);
        const uint32_t n = get(m, kCounts + 4u * layer);
        if (static_cast<int32_t>(n) > 0) put(m, kCounts + 4u * layer, n - 1u);
    }

    // The heads kept by the task 0x3EFD20 while layers 0..10 are hidden (state 2 or 3), else 0.
    inline uint32_t hiddenHeads(const uint8_t *m, uint32_t &layers)
    {
        const uint32_t owner = get(m, kHideOwner);
        if (!address(owner)) return 0u;
        const uint32_t task = get(m, owner + 0xA8u);
        if (!address(task) || get(m, task + 0x14u) != kHideVtable) return 0u;
        const uint32_t state = get(m, task + kHideState);
        layers = get(m, task + kHideLayers);
        return (state == 2u || state == 3u) && layers <= kLayers ? task + kHideHeads : 0u;
    }

    // Takes every node of an object out of a set of lists; returns how many.
    inline uint32_t remove(uint8_t *m, uint32_t heads, uint32_t layers, uint32_t obj, uint32_t &where)
    {
        uint32_t found = 0u;
        for (uint32_t l = 0u; l < layers; ++l)
        {
            uint32_t link = heads + 12u * l;
            for (uint32_t k = 0u; k < kMaxNodes; ++k)
            {
                const uint32_t node = get(m, link);
                if (!address(node)) break;
                if (get(m, node + 8u) == obj)
                {
                    unlink(m, link, node, l);
                    ++found;
                    where = l;
                }
                else
                    link = node;
            }
        }
        return found;
    }
}
