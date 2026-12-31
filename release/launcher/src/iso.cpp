#include "iso.h"

#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

namespace
{
    // ---- What is copied out of the images -------------------------------------------------------
    // Patterns, * and ? allowed; folders with a backslash. <boot> is the program named in SYSTEM.CNF
    // (SLUS_210.41 on disc 1, SLUS_210.44 on disc 2). "*" alone copies the whole disc.
    // To try more files without a new build: extra_files= in settings.ini.
    const wchar_t *const kFilesToCopy[] = {
        L"<boot>",
        L"SYSTEM.CNF",
        L"MODULES\\*",
    };

    // ---- How the discs are told apart -----------------------------------------------------------
    // The program name differs (SYSTEM.CNF) and so does LSD.PKB; both must fit. The program itself
    // is the same file on both discs; its checksum is checked when it is copied.
    struct KnownDisc
    {
        int disc;
        const wchar_t *boot;
        uint32_t lsdSize;
    };
    constexpr KnownDisc kDiscs[] = {
        {1, L"SLUS_210.41", 2306114928u},
        {2, L"SLUS_210.44", 2835891584u},
    };
    constexpr uint32_t kBootSize = 2359080u;
    constexpr uint32_t kBootCrc = 0x0554abbfu;

    constexpr uint32_t kSector = 2048;
    const wchar_t kConvert[] = L"This is not an ISO image. Please convert it to ISO (.iso, 2048 bytes per sector) and choose the new file.";
    const wchar_t kDamaged[] = L"This image is not complete or is damaged. Please make it again from your disc.";

    struct Handle
    {
        HANDLE h = INVALID_HANDLE_VALUE;
        explicit Handle(HANDLE v) : h(v) {}
        ~Handle() { close(); }
        Handle(const Handle &) = delete;
        Handle &operator=(const Handle &) = delete;
        explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
        void close()
        {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    };

    HANDLE openImage(const std::wstring &path)
    {
        return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    }

    bool readAt(HANDLE file, uint64_t offset, void *to, uint32_t size)
    {
        LARGE_INTEGER pos;
        pos.QuadPart = static_cast<LONGLONG>(offset);
        DWORD got = 0;
        return SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) && ReadFile(file, to, size, &got, nullptr) && got == size;
    }

    uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

    // Reads one folder of the disc and the folders in it. False = damaged.
    bool readFolder(HANDLE file, uint64_t imageSize, uint32_t sector, uint32_t size, const std::wstring &prefix, int depth,
                    std::vector<IsoFile> &out)
    {
        if (depth > 8 || size == 0 || size > (1u << 20) || uint64_t(sector) * kSector + size > imageSize)
            return false;
        std::vector<uint8_t> data(size);
        if (!readAt(file, uint64_t(sector) * kSector, data.data(), size))
            return false;
        for (uint32_t at = 0; at < size;)
        {
            const uint32_t length = data[at];
            if (length == 0) // records do not cross sectors; the rest of this one is empty
            {
                at = (at / kSector + 1) * kSector;
                continue;
            }
            const uint8_t *r = data.data() + at;
            if (length < 34 || at + length > size || 33u + r[32] > length)
                return false;
            const uint32_t nameLength = r[32];
            if (!(nameLength == 1 && r[33] <= 1)) // not "." and ".."
            {
                std::wstring name;
                for (uint32_t i = 0; i < nameLength && r[33 + i] != ';'; ++i)
                {
                    const uint8_t c = r[33 + i];
                    if (c < 0x20 || c > 0x7e || std::strchr("\\/:*?\"<>|", c))
                        return false;
                    name += static_cast<wchar_t>(c);
                }
                while (!name.empty() && name.back() == L'.')
                    name.pop_back();
                if (name.empty() || out.size() > 20000)
                    return false;
                const uint32_t fileSector = le32(r + 2), fileSize = le32(r + 10);
                if (r[25] & 2)
                {
                    if (!readFolder(file, imageSize, fileSector, fileSize, prefix + name + L"\\", depth + 1, out))
                        return false;
                }
                else
                {
                    if (uint64_t(fileSector) * kSector + fileSize > imageSize)
                        return false;
                    out.push_back({prefix + name, fileSector, fileSize});
                }
            }
            at += length;
        }
        return true;
    }

    const IsoFile *findFile(const std::vector<IsoFile> &files, const wchar_t *path)
    {
        for (const IsoFile &f : files)
            if (_wcsicmp(f.path.c_str(), path) == 0)
                return &f;
        return nullptr;
    }

    // The program name in SYSTEM.CNF: "BOOT2 = cdrom0:\SLUS_210.41;1" -> "SLUS_210.41".
    std::wstring bootName(const std::string &cnf)
    {
        const size_t boot = cnf.find("BOOT2");
        if (boot == std::string::npos)
            return {};
        const std::string line = cnf.substr(boot, cnf.find_first_of("\r\n", boot) - boot);
        size_t from = line.find_last_of("\\/:=");
        if (from == std::string::npos)
            return {};
        const std::string name = line.substr(from + 1, line.find(';', from) - from - 1);
        std::wstring out;
        for (const char c : name)
            if (c > ' ' && c < 0x7f)
                out += static_cast<wchar_t>(c);
        return out;
    }

    bool isOneOf(const std::wstring &text, std::initializer_list<const wchar_t *> list)
    {
        return std::any_of(list.begin(), list.end(), [&](const wchar_t *s) { return _wcsicmp(text.c_str(), s) == 0; });
    }

    uint64_t fileSizeOf(const std::wstring &path) // UINT64_MAX = no such file
    {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return UINT64_MAX;
        return uint64_t(a.nFileSizeHigh) << 32 | a.nFileSizeLow;
    }

    std::wstring megabytes(uint64_t bytes) { return std::to_wstring((bytes + (1u << 20) - 1) >> 20) + L" MB"; }
}

uint32_t crc32(uint32_t crc, const uint8_t *data, size_t size)
{
    static const auto table = []
    {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    while (size--)
        crc = table[(crc ^ *data++) & 0xff] ^ (crc >> 8);
    return ~crc;
}

bool makeFolder(const std::wstring &path)
{
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a != INVALID_FILE_ATTRIBUTES)
        return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos && slash > 2 && !makeFolder(path.substr(0, slash)))
        return false;
    return CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool readDisc(const std::wstring &image, IsoInfo &info, std::wstring &error)
{
    info = {};
    const std::wstring ext = PathFindExtensionW(image.c_str());
    if (isOneOf(ext, {L".zip", L".7z", L".rar"}))
        return error = L"This is a packed file. Please unpack it first and choose the .iso file.", false;
    if (isOneOf(ext, {L".bin", L".cue", L".chd", L".zst", L".cso", L".zso", L".gz", L".mdf", L".mds", L".nrg", L".ccd"}))
        return error = kConvert, false;

    Handle file(openImage(image));
    LARGE_INTEGER length{};
    if (!file || !GetFileSizeEx(file.h, &length))
    {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
            error = L"The image file was not found. Please choose it again.";
        else
            error = L"The image file cannot be opened (Windows error " + std::to_wstring(code) + L").";
        return false;
    }
    const uint64_t size = static_cast<uint64_t>(length.QuadPart);

    uint8_t head[16] = {};
    if (!readAt(file.h, 0, head, sizeof(head)))
        return error = size < sizeof(head) ? kDamaged : L"The image file cannot be read.", false;
    static const uint8_t rawSync[12] = {0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0};
    if (std::memcmp(head, rawSync, 12) == 0 || std::memcmp(head, "CISO", 4) == 0 || std::memcmp(head, "ZISO", 4) == 0 ||
        std::memcmp(head, "MComprHD", 8) == 0 || std::memcmp(head, "\x28\xb5\x2f\xfd", 4) == 0 || std::memcmp(head, "\x1f\x8b", 2) == 0)
        return error = kConvert, false;

    uint8_t volume[kSector];
    if (!readAt(file.h, 16 * kSector, volume, kSector))
        return error = kDamaged, false;
    if (std::memcmp(volume, "\x01" "CD001", 6) != 0)
        return error = L"This file is not a PlayStation 2 disc image, or it is damaged.", false;
    const uint8_t *root = volume + 156;
    if ((volume[128] | volume[129] << 8) != kSector || uint64_t(le32(volume + 80)) * kSector > size ||
        !readFolder(file.h, size, le32(root + 2), le32(root + 10), L"", 0, info.files))
        return error = kDamaged, false;

    const IsoFile *cnf = findFile(info.files, L"SYSTEM.CNF");
    if (!cnf || cnf->size == 0 || cnf->size > 4096)
        return error = L"This is not a PlayStation 2 game disc.", false;
    std::string text(cnf->size, '\0');
    if (!readAt(file.h, uint64_t(cnf->sector) * kSector, text.data(), cnf->size))
        return error = kDamaged, false;
    info.bootName = bootName(text);

    const KnownDisc *known = nullptr;
    for (const KnownDisc &d : kDiscs)
        if (_wcsicmp(info.bootName.c_str(), d.boot) == 0)
            known = &d;
    if (!known)
        return error = L"Only the USA version of Shadow Hearts: Covenant works (SLUS-21041). This image is another game or another version" +
                       (info.bootName.empty() ? std::wstring(L".") : L" (" + info.bootName + L")."), false;
    const IsoFile *lsd = findFile(info.files, L"LSD.PKB");
    const IsoFile *boot = findFile(info.files, known->boot);
    if (!lsd || lsd->size != known->lsdSize || !boot || boot->size != kBootSize)
        return error = L"This image was changed or is damaged: its files do not have the right sizes. Please use an unchanged image of your USA disc.", false;
    info.disc = known->disc;
    return true;
}

bool filesToCopy(const IsoInfo &info, const std::wstring &extra, std::vector<IsoFile> &out, std::wstring &error)
{
    std::vector<std::wstring> patterns(std::begin(kFilesToCopy), std::end(kFilesToCopy));
    for (size_t from = 0; from < extra.size();)
    {
        const size_t comma = std::min(extra.find(L',', from), extra.size());
        std::wstring p = extra.substr(from, comma - from);
        p.erase(0, std::min(p.find_first_not_of(L' '), p.size()));
        p.erase(p.find_last_not_of(L' ') + 1);
        if (!p.empty())
            patterns.push_back(p);
        from = comma + 1;
    }
    std::vector<bool> take(info.files.size());
    for (const std::wstring &p : patterns)
    {
        const std::wstring pattern = p == L"<boot>" ? info.bootName : p;
        bool found = false;
        for (size_t i = 0; i < info.files.size(); ++i)
            if (PathMatchSpecW(info.files[i].path.c_str(), pattern.c_str()))
                take[i] = found = true;
        if (!found)
            return error = L"The image has no file \"" + pattern + L"\".", false;
    }
    out.clear();
    for (size_t i = 0; i < info.files.size(); ++i)
        if (take[i])
            out.push_back(info.files[i]);
    // The program first: its checksum is the best test of the image.
    std::stable_partition(out.begin(), out.end(), [&](const IsoFile &f) { return f.path == info.bootName; });
    return true;
}

std::vector<IsoFile> missingFiles(const std::vector<IsoFile> &files, const std::wstring &folder)
{
    std::vector<IsoFile> out;
    for (const IsoFile &f : files)
        if (fileSizeOf(folder + L"\\" + f.path) != f.size)
            out.push_back(f);
    return out;
}

CopyResult copyFiles(const std::wstring &image, const std::vector<IsoFile> &files, const std::wstring &folder,
                     const std::atomic<bool> &cancel, const std::function<void(uint64_t, uint64_t)> &progress, std::wstring &error)
{
    constexpr uint32_t kBuffer = 1u << 20;
    uint64_t all = 0, done = 0;
    for (const IsoFile &f : files)
        all += f.size;
    progress(0, all);
    if (!makeFolder(folder))
        return error = L"The launcher cannot write to its folder. Please move the whole folder to a place where you can write, for example C:\\Games\\SHC.",
               CopyResult::Failed;

    ULARGE_INTEGER space{};
    if (!GetDiskFreeSpaceExW(folder.c_str(), &space, nullptr, nullptr))
        space.QuadPart = UINT64_MAX;
#ifdef SHC_TEST_HOOKS
    wchar_t hook[64] = {};
    if (GetEnvironmentVariableW(L"SHCTEST_FAIL", hook, 64) && wcsstr(hook, L"disk"))
        space.QuadPart = 1000;
#endif
    const uint64_t need = all + (64ull << 20); // some room for saves and logs
    if (space.QuadPart < need)
        return error = L"There is not enough free disk space: " + megabytes(need) + L" are needed, " + megabytes(space.QuadPart) + L" are free.",
               CopyResult::Failed;

    Handle in(openImage(image));
    if (!in)
        return error = L"The image file cannot be opened.", CopyResult::Failed;
    std::unique_ptr<void, decltype([](void *p) { VirtualFree(p, 0, MEM_RELEASE); })> buffer(
        VirtualAlloc(nullptr, kBuffer, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!buffer)
        return error = L"There is not enough memory.", CopyResult::Failed;
    auto *data = static_cast<uint8_t *>(buffer.get());

    for (const IsoFile &f : files)
    {
        const std::wstring target = folder + L"\\" + f.path, temp = target + L".part";
        const auto fail = [&](Handle &h, const std::wstring &text)
        {
            h.close();
            DeleteFileW(temp.c_str());
            error = text;
            return CopyResult::Failed;
        };
        const auto writeError = [&]
        {
            const DWORD code = GetLastError();
            return L"The file " + f.path + (code == ERROR_DISK_FULL ? std::wstring(L" cannot be written: the disk is full.")
                                                                   : L" cannot be written (Windows error " + std::to_wstring(code) + L").");
        };
        makeFolder(target.substr(0, target.find_last_of(L'\\')));
        Handle out(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!out)
            return error = writeError(), CopyResult::Failed;
        uint32_t crc = 0;
        for (uint32_t at = 0; at < f.size;)
        {
            if (cancel)
            {
                out.close();
                DeleteFileW(temp.c_str());
                return CopyResult::Cancelled;
            }
            const uint32_t part = std::min(kBuffer, f.size - at);
            if (!readAt(in.h, uint64_t(f.sector) * kSector + at, data, part))
                return fail(out, L"The image file cannot be read at the file " + f.path + L". It may be damaged.");
            DWORD wrote = 0;
            if (!WriteFile(out.h, data, part, &wrote, nullptr) || wrote != part)
                return fail(out, writeError());
            if (f.size == kBootSize)
                crc = crc32(crc, data, part);
            at += part;
            done += part;
            progress(done, all);
        }
        const bool isBoot = std::any_of(std::begin(kDiscs), std::end(kDiscs), [&](const KnownDisc &d) { return f.path == d.boot; });
        if (isBoot && crc != kBootCrc)
            return fail(out, L"The game program in this image was changed or is damaged (" + f.path + L"). Please use an unchanged image of your USA disc.");
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(out.h, &size) || size.QuadPart != f.size)
            return fail(out, L"The file " + f.path + L" was not written completely.");
        out.close();
        SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL); // a read-only old copy would stop the rename
        if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            const std::wstring text = writeError();
            return fail(out, text);
        }
    }
    return CopyResult::Done;
}
