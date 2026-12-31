// Takes private names out of logs and packs the report file.
#pragma once
#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

// Replaces folders and names in text that may be in the ANSI code page (the game) or UTF-8 (the
// launcher). Any case; \ and / count as the same, also doubled as in "C:\\Games".
class Cleaner
{
public:
    Cleaner();
    void folder(const std::wstring &path, const char *put); // also its short 8.3 and its resolved form
    void name(const std::wstring &name, const char *put);   // only where it is a whole part of a path
    // before: the character in front of the text (0 = none).
    void clean(std::string_view text, char before, std::string &out) const;
    std::string clean(std::string_view text) const
    {
        std::string out;
        clean(text, 0, out);
        return out;
    }

private:
    struct Rule
    {
        std::string find; // folded, single backslashes
        std::string put;
        bool isName;
    };
    std::vector<Rule> rules; // longest first
    unsigned char fold[256];
    bool starts[256] = {};
    void add(const std::wstring &text, const char *put, bool isName);
    size_t match(std::string_view text, size_t at, const Rule &rule) const;
};

// Cleans a whole log of any size: through a temporary file, then renamed. Adds a last line that marks
// it as done; does nothing if that is there. False: the log is as it was.
bool cleanLog(const std::wstring &path, const Cleaner &cleaner);

// The first 200 KB and the last 2 MB of a log, cleaned. False: cannot be read.
bool cleanExcerpt(const std::wstring &path, const Cleaner &cleaner, std::string &out);

// A zip file with stored (not compressed) files. Names in ASCII.
class ZipWriter
{
public:
    void add(const std::string &name, const std::string &data);
    std::string finish();

private:
    std::string body, directory;
    unsigned count = 0;
};
