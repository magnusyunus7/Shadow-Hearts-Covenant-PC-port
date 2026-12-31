#include "report.h"

#include "iso.h" // crc32

#include <algorithm>

namespace
{
    const char kMark[] = "[launcher] folder and user names were taken out of this log\n";
    constexpr size_t kHead = 200u << 10, kTail = 2u << 20;

    struct File
    {
        HANDLE h;
        explicit File(HANDLE v) : h(v) {}
        ~File() { close(); }
        File(const File &) = delete;
        File &operator=(const File &) = delete;
        bool ok() const { return h != INVALID_HANDLE_VALUE; }
        void close()
        {
            if (ok())
                CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    };

    HANDLE openToRead(const std::wstring &path)
    {
        return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    }

    bool readPart(HANDLE h, uint64_t offset, size_t size, std::string &out)
    {
        out.resize(size);
        LARGE_INTEGER pos;
        pos.QuadPart = LONGLONG(offset);
        DWORD got = 0;
        if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) || !ReadFile(h, out.data(), DWORD(size), &got, nullptr))
            return false;
        out.resize(got);
        return true;
    }

    bool isSlash(char c) { return c == '\\' || c == '/'; }

    // Can c go on a file name? Then a match that ends in front of it is not the whole name.
    bool nameGoesOn(char c)
    {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x80 || (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || c == '_' || c == '-' || c == '~';
    }
}

Cleaner::Cleaner()
{
    CPINFO info{};
    const bool oneByte = GetCPInfo(CP_ACP, &info) && info.MaxCharSize == 1;
    for (int i = 0; i < 256; ++i)
    {
        char c = static_cast<char>(i);
        if (i >= 'A' && i <= 'Z')
            c = static_cast<char>(i + 32);
        else if (i >= 0x80 && oneByte)
            CharLowerBuffA(&c, 1);
        fold[i] = static_cast<unsigned char>(c == '/' ? '\\' : c);
    }
}

void Cleaner::add(const std::wstring &text, const char *put, bool isName)
{
    for (const UINT cp : {UINT(CP_ACP), UINT(CP_UTF8)})
    {
        std::string bytes(text.size() * 4, '\0');
        bytes.resize(size_t(WideCharToMultiByte(cp, 0, text.data(), int(text.size()), bytes.data(), int(bytes.size()), nullptr, nullptr)));
        Rule r{{}, put, isName};
        for (const char c : bytes)
        {
            const char f = static_cast<char>(fold[static_cast<unsigned char>(c)]);
            if (f != '\\' || r.find.empty() || r.find.back() != '\\')
                r.find += f;
        }
        if (r.find.empty() || std::any_of(rules.begin(), rules.end(), [&](const Rule &o) { return o.find == r.find && o.isName == isName; }))
            continue; // the first name given to a folder stays
        starts[static_cast<unsigned char>(r.find[0])] = true;
        rules.push_back(std::move(r));
    }
    std::stable_sort(rules.begin(), rules.end(), [](const Rule &a, const Rule &b) { return a.find.size() > b.find.size(); });
}

void Cleaner::folder(const std::wstring &path, const char *put)
{
    std::vector<std::wstring> forms{path};
    std::wstring other(32768, L'\0');
    DWORD n = GetShortPathNameW(path.c_str(), other.data(), DWORD(other.size()));
    if (n && n < other.size())
        forms.push_back(other.substr(0, n));
    const File h(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (h.ok() && (n = GetFinalPathNameByHandleW(h.h, other.data(), DWORD(other.size()), 0)) != 0 && n < other.size())
    {
        const std::wstring real = other.substr(0, n);
        forms.push_back(real.starts_with(L"\\\\?\\UNC\\") ? L"\\" + real.substr(7) : real.starts_with(L"\\\\?\\") ? real.substr(4) : real);
    }
    for (std::wstring f : forms)
    {
        while (!f.empty() && (f.back() == L'\\' || f.back() == L'/' || f.back() == L'.'))
            f.pop_back();
        if (f.size() > 2) // "D:" alone tells nothing about the player
            add(f, put, false);
    }
}

void Cleaner::name(const std::wstring &name, const char *put)
{
    if (!name.empty())
        add(name, put, true);
}

size_t Cleaner::match(std::string_view text, size_t at, const Rule &rule) const
{
    size_t i = at;
    for (const char want : rule.find)
    {
        if (i >= text.size() || fold[static_cast<unsigned char>(text[i])] != static_cast<unsigned char>(want))
            return 0;
        ++i;
        while (want == '\\' && i < text.size() && isSlash(text[i]))
            ++i;
    }
    return i < text.size() && nameGoesOn(text[i]) ? 0 : i - at;
}

void Cleaner::clean(std::string_view text, char before, std::string &out) const
{
    size_t from = 0;
    for (size_t i = 0; i < text.size();)
    {
        size_t length = 0;
        if (starts[fold[static_cast<unsigned char>(text[i])]])
            for (const Rule &r : rules)
            {
                if (r.isName && !isSlash(i ? text[i - 1] : before))
                    continue;
                if ((length = match(text, i, r)) != 0)
                {
                    out.append(text.substr(from, i - from));
                    out += r.put;
                    from = i += length;
                    break;
                }
            }
        if (!length)
            ++i;
    }
    out.append(text.substr(from));
}

bool cleanLog(const std::wstring &path, const Cleaner &cleaner)
{
    File in(openToRead(path));
    LARGE_INTEGER size{};
    FILETIME created{}, accessed{}, written{};
    if (!in.ok() || !GetFileSizeEx(in.h, &size) || !GetFileTime(in.h, &created, &accessed, &written))
        return false;
    const std::string_view mark = kMark;
    std::string part;
    if (uint64_t(size.QuadPart) >= mark.size() && readPart(in.h, uint64_t(size.QuadPart) - mark.size(), mark.size(), part) && part == mark)
        return true;

    const std::wstring temp = path + L".part";
    File out(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!out.ok())
        return false;
    constexpr size_t kBlock = 1u << 20;
    std::string rest, result;
    char before = 0;
    bool ok = true;
    for (uint64_t at = 0;;)
    {
        if (!readPart(in.h, at, kBlock, part))
        {
            ok = false;
            break;
        }
        const bool end = part.empty();
        at += part.size();
        rest += part;
        // Whole lines only, so that no path is cut; a "line" without an end goes on at 8 MB.
        size_t take = end ? rest.size() : rest.rfind('\n') + 1; // npos + 1 = 0
        if (!end && take == 0 && rest.size() > 8 * kBlock)
            take = rest.size() - 1024;
        result.clear();
        cleaner.clean(std::string_view(rest).substr(0, take), before, result);
        if (take)
            before = rest[take - 1];
        rest.erase(0, take);
        if (end)
            result += (before && before != '\n' ? "\n" : "") + std::string(mark);
        DWORD wrote = 0;
        if (!WriteFile(out.h, result.data(), DWORD(result.size()), &wrote, nullptr) || wrote != result.size())
        {
            ok = false;
            break;
        }
        if (end)
            break;
    }
    SetFileTime(out.h, &created, &accessed, &written); // the time of the run names the log later
    in.close();
    out.close();
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool cleanExcerpt(const std::wstring &path, const Cleaner &cleaner, std::string &out)
{
    const File in(openToRead(path));
    LARGE_INTEGER length{};
    if (!in.ok() || !GetFileSizeEx(in.h, &length))
        return false;
    const auto size = uint64_t(length.QuadPart);
    std::string part;
    out.clear();
    if (size <= kHead + kTail)
    {
        if (!readPart(in.h, 0, size_t(size), part))
            return false;
        cleaner.clean(part, 0, out);
        return true;
    }
    if (!readPart(in.h, 0, kHead, part))
        return false;
    if (const size_t line = part.rfind('\n'); line != std::string::npos)
        part.resize(line + 1);
    cleaner.clean(part, 0, out);
    const uint64_t shown = part.size();
    if (!readPart(in.h, size - kTail, kTail, part))
        return false;
    if (const size_t line = part.find('\n'); line != std::string::npos)
        part.erase(0, line + 1);
    out += "\n[launcher] " + std::to_string((size - shown - part.size()) >> 10) + " KB left out here\n\n";
    cleaner.clean(part, 0, out);
    return true;
}

namespace
{
    void put16(std::string &s, unsigned v) { s += {char(v & 255), char(v >> 8 & 255)}; }
    void put32(std::string &s, uint32_t v)
    {
        put16(s, v & 0xffff);
        put16(s, v >> 16);
    }
}

void ZipWriter::add(const std::string &name, const std::string &data)
{
    FILETIME utc, local;
    WORD date = 0, time = 0;
    GetSystemTimeAsFileTime(&utc);
    FileTimeToLocalFileTime(&utc, &local);
    FileTimeToDosDateTime(&local, &date, &time);
    std::string common; // the same in both headers
    put16(common, 20);  // version 2.0
    put16(common, 0);
    put16(common, 0); // stored
    put16(common, time);
    put16(common, date);
    put32(common, crc32(0, reinterpret_cast<const uint8_t *>(data.data()), data.size()));
    put32(common, uint32_t(data.size()));
    put32(common, uint32_t(data.size()));
    put16(common, unsigned(name.size()));
    put16(common, 0);
    const auto offset = uint32_t(body.size());
    body += "PK\x03\x04" + common + name;
    body += data;
    directory += "PK\x01\x02";
    put16(directory, 20);
    directory += common;
    put16(directory, 0); // comment
    put16(directory, 0); // disk
    put16(directory, 0); // attributes
    put32(directory, 0);
    put32(directory, offset);
    directory += name;
    ++count;
}

std::string ZipWriter::finish()
{
    std::string end = "PK\x05\x06";
    put32(end, 0);
    put16(end, count);
    put16(end, count);
    put32(end, uint32_t(directory.size()));
    put32(end, uint32_t(body.size()));
    put16(end, 0);
    return body + directory + end;
}
