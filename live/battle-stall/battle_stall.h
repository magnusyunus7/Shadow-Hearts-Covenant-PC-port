#pragma once

#include <chrono>
#include <cstdint>

class BattleStallWatch
{
public:
    using Clock = std::chrono::steady_clock;

    bool observe(Clock::time_point now, bool battle, uint64_t dma)
    {
        if (!battle || !armed_ || dma != lastDma_)
        {
            armed_ = battle;
            captured_ = false;
            lastDma_ = dma;
            lastProgress_ = now;
            return false;
        }

        if (captured_ || now - lastProgress_ < std::chrono::seconds(3))
            return false;

        captured_ = true;
        return true;
    }

private:
    bool armed_ = false;
    bool captured_ = false;
    uint64_t lastDma_ = 0;
    Clock::time_point lastProgress_{};
};
