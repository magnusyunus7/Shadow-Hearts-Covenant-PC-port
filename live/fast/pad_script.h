// Live pad script (PS2X_PAD_SCRIPT=<file>): the file is reread whenever it changes and its steps are
// played from the start, pressing buttons on top of the real keyboard/gamepad.
//
//   # comment
//   cross              press for 120 ms, then 250 ms released (defaults)
//   start 200 800      hold 200 ms, then 800 ms released
//   up+cross 2000 0    several buttons at once
//   wait 3000          nothing pressed for 3 s
//   repeat 5 cross 120 400    the same step five times
//
// Buttons: up down left right cross circle square triangle l1 r1 l2 r2 start select l3 r3.
// Progress lines ("[padscript] ...") go to stderr.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace pad_script
{
struct Step
{
    uint16_t mask = 0; // PS2 button bits (1 = pressed here; the pad reports them inverted)
    int holdMs = 0;
    int gapMs = 0;
    std::string text;
};

inline uint16_t buttonBit(const std::string &name)
{
    static const struct { const char *n; uint16_t b; } kMap[] = {
        {"select", 0x0001}, {"l3", 0x0002}, {"r3", 0x0004}, {"start", 0x0008}, {"up", 0x0010},
        {"right", 0x0020}, {"down", 0x0040}, {"left", 0x0080}, {"l2", 0x0100}, {"r2", 0x0200},
        {"l1", 0x0400}, {"r1", 0x0800}, {"triangle", 0x1000}, {"circle", 0x2000}, {"cross", 0x4000},
        {"square", 0x8000}};
    for (const auto &m : kMap)
        if (name == m.n)
            return m.b;
    return 0;
}

class Player
{
public:
    // Returns the buttons the script presses right now (PS2 bit layout, 1 = pressed).
    uint16_t pressed()
    {
        static const char *path = std::getenv("PS2X_PAD_SCRIPT");
        if (!path || !*path)
            return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (now - lastCheck_ > std::chrono::milliseconds(100))
        {
            lastCheck_ = now;
            reloadIfChanged(path, now);
        }
        while (index_ < steps_.size())
        {
            const Step &s = steps_[index_];
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - stepStart_).count();
            if (elapsed < s.holdMs)
                return s.mask;
            if (elapsed < s.holdMs + s.gapMs)
                return 0;
            stepStart_ += std::chrono::milliseconds(s.holdMs + s.gapMs);
            ++index_;
            if (index_ < steps_.size())
                std::fprintf(stderr, "[padscript] step %zu/%zu: %s\n", index_ + 1, steps_.size(),
                             steps_[index_].text.c_str());
            else
                std::fprintf(stderr, "[padscript] done\n");
        }
        return 0;
    }

private:
    void reloadIfChanged(const char *path, std::chrono::steady_clock::time_point now)
    {
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(path, ec);
        if (ec || (loaded_ && t == stamp_))
            return;
        stamp_ = t;
        loaded_ = true;
        std::ifstream in(path);
        std::vector<Step> steps;
        std::string line;
        while (std::getline(in, line))
        {
            if (const auto hash = line.find('#'); hash != std::string::npos)
                line.erase(hash);
            std::istringstream ls(line);
            std::string word;
            if (!(ls >> word))
                continue;
            std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            int repeat = 1;
            if (word == "repeat")
            {
                ls >> repeat;
                if (!(ls >> word))
                    continue;
            }
            Step s;
            s.text = line;
            if (word == "wait")
            {
                ls >> s.gapMs;
            }
            else
            {
                std::istringstream parts(word);
                std::string part;
                bool ok = true;
                while (std::getline(parts, part, '+'))
                {
                    const uint16_t b = buttonBit(part);
                    ok = ok && b != 0;
                    s.mask |= b;
                }
                if (!ok)
                {
                    std::fprintf(stderr, "[padscript] unknown button in \"%s\"\n", line.c_str());
                    continue;
                }
                s.holdMs = 120;
                s.gapMs = 250;
                ls >> s.holdMs >> s.gapMs;
            }
            for (int i = 0; i < std::max(1, repeat); ++i)
                steps.push_back(s);
        }
        steps_ = std::move(steps);
        index_ = 0;
        stepStart_ = now;
        std::fprintf(stderr, "[padscript] loaded %zu steps from %s\n", steps_.size(), path);
        if (!steps_.empty())
            std::fprintf(stderr, "[padscript] step 1/%zu: %s\n", steps_.size(), steps_[0].text.c_str());
    }

    std::mutex mutex_;
    std::vector<Step> steps_;
    size_t index_ = 0;
    bool loaded_ = false;
    std::filesystem::file_time_type stamp_{};
    std::chrono::steady_clock::time_point stepStart_{};
    std::chrono::steady_clock::time_point lastCheck_{};
};

inline Player &player()
{
    static Player p;
    return p;
}
} // namespace pad_script
