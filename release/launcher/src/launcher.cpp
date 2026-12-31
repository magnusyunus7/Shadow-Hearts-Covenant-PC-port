// Launcher of the Shadow Hearts: Covenant PC port: choose the disc images, copy the few files the
// game needs out of them, start the game with the right settings.
#include "iso.h"
#include "report.h"
#include "resource.h"
#include "version.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dxgi.h>
#include <intrin.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <map>
#include <memory>
#include <thread>

using std::wstring;

namespace
{
    const wchar_t kTitle[] = TEXT(SHC_TITLE);
    const wchar_t kGameExe[] = L"SHC.exe";
    constexpr size_t kKeepLogs = 10;       // older logs besides game.log
    constexpr uint64_t kKeepLogBytes = 300ull << 20;
    constexpr size_t kReportLogs = 3;      // logs in the report file
    constexpr size_t kMaxFolderLength = 180; // the game's own file names come on top of it (limit 259)

    // Results of the command line. Otherwise --play returns the exit code of the game.
    enum : int { kOk = 0, kUsage = 1000, kFailed = 1001, kAlreadyRunning = 1002 };

    // Number of drawing threads for "Automatic". Measured: one per real core is best, whatever the
    // number of logical processors (6 cores: 58-59 of 60 pictures/s with 6, 55-58 with 4).
    int autoWorkers(int cores, int threads)
    {
        (void)threads;
        return std::clamp(cores, 2, 8);
    }
    constexpr int kEnoughCores = 4; // about 57 pictures/s with 4; fewer cores are too slow

    // ---- Texts and paths ------------------------------------------------------------------------
    std::string utf8(const wstring &s)
    {
        std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr), '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr);
        return out;
    }

    wstring fromBytes(UINT codePage, DWORD flags, const char *data, size_t size)
    {
        wstring out(MultiByteToWideChar(codePage, flags, data, int(size), nullptr, 0), L'\0');
        MultiByteToWideChar(codePage, flags, data, int(size), out.data(), int(out.size()));
        return out;
    }

    wstring trimmed(const wstring &s)
    {
        const size_t a = s.find_first_not_of(L" \t\r\n");
        return a == wstring::npos ? wstring() : s.substr(a, s.find_last_not_of(L" \t\r\n") - a + 1);
    }

    bool sameText(const wstring &a, const wstring &b) { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL; }

    bool startsWith(const wstring &text, const wstring &with)
    {
        return text.size() >= with.size() && sameText(text.substr(0, with.size()), with);
    }

    bool fileExists(const wstring &path)
    {
        const DWORD a = GetFileAttributesW(path.c_str());
        return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
    }

    wstring envVar(const wchar_t *name)
    {
        wstring out(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
        out.resize(out.empty() ? 0 : GetEnvironmentVariableW(name, out.data(), DWORD(out.size())));
        return out;
    }

    // The game gets paths in the ANSI code page of Windows. True if nothing is lost on the way.
    bool ansiSafe(const wstring &s)
    {
        const UINT cp = GetACP();
        if (cp == CP_UTF8 || s.empty())
            return true;
        BOOL lost = FALSE;
        std::string narrow(s.size() * 4, '\0');
        const int n = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, s.data(), int(s.size()), narrow.data(), int(narrow.size()), nullptr, &lost);
        return n > 0 && !lost && fromBytes(cp, 0, narrow.data(), size_t(n)) == s;
    }

    // The real path of a file or folder (links and substituted drives resolved), for comparisons.
    wstring finalPath(const wstring &path)
    {
        const HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return path;
        wstring out(32768, L'\0');
        const DWORD n = GetFinalPathNameByHandleW(h, out.data(), DWORD(out.size()), 0);
        CloseHandle(h);
        if (n == 0 || n >= out.size())
            return path;
        out.resize(n);
        return out;
    }

    struct Folders
    {
        wstring root, game, saves, logs, captures, ini;
        wstring disc(int n) const { return root + L"\\data\\disc" + std::to_wstring(n); }
        wstring exe() const { return game + L"\\" + kGameExe; }
    } g_dir;

    void findFolders()
    {
        wstring exe(32768, L'\0');
        exe.resize(GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size())));
        wstring root = exe.substr(0, exe.find_last_of(L'\\'));
        if (root.size() == 2 && root[1] == L':')
            root += L"\\."; // directly on a drive
        g_dir = {root, root + L"\\game", root + L"\\saves", root + L"\\logs", root + L"\\captures", root + L"\\settings.ini"};
    }

    // ---- settings.ini ---------------------------------------------------------------------------
    struct Settings
    {
        wstring image[2];
        bool fullScreen = false;
        int threads = 0; // 0 = automatic
        wstring extraFiles;
        wstring envText; // the lines of [env] as the player wrote them
        std::vector<std::pair<wstring, wstring>> env;
    } g_set;

    void loadSettings()
    {
        g_set = {};
        const HANDLE h = CreateFileW(g_dir.ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return;
        std::string raw(1u << 20, '\0');
        DWORD got = 0;
        if (!ReadFile(h, raw.data(), DWORD(raw.size()), &got, nullptr))
            got = 0;
        CloseHandle(h);
        raw.resize(got);

        wstring text;
        if (raw.starts_with("\xff\xfe"))
            text.assign(reinterpret_cast<const wchar_t *>(raw.data() + 2), (raw.size() - 2) / 2);
        else if (!raw.empty())
        {
            const size_t skip = raw.starts_with("\xef\xbb\xbf") ? 3 : 0;
            text = fromBytes(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data() + skip, raw.size() - skip);
            if (text.empty()) // saved by an old editor
                text = fromBytes(CP_ACP, 0, raw.data() + skip, raw.size() - skip);
        }

        bool inEnv = false;
        for (size_t at = 0; at < text.size();)
        {
            const size_t end = std::min(text.find(L'\n', at), text.size());
            const wstring line = trimmed(text.substr(at, end - at));
            at = end + 1;
            if (!line.empty() && line[0] == L'[')
            {
                inEnv = sameText(line, L"[env]");
                continue;
            }
            if (inEnv)
                g_set.envText += line + L"\r\n";
            const size_t equals = line.find(L'=');
            if (line.empty() || line[0] == L';' || line[0] == L'#' || equals == wstring::npos || equals == 0)
                continue;
            const wstring key = trimmed(line.substr(0, equals));
            wstring value = trimmed(line.substr(equals + 1));
            if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"')
                value = value.substr(1, value.size() - 2);
            if (inEnv)
                g_set.env.emplace_back(key, value);
            else if (sameText(key, L"disc1_image") || sameText(key, L"disc2_image"))
                g_set.image[key[4] - L'1'] = value.empty() || !PathIsRelativeW(value.c_str()) ? value : g_dir.root + L"\\" + value;
            else if (sameText(key, L"full_screen"))
                g_set.fullScreen = value == L"1";
            else if (sameText(key, L"drawing_threads"))
            {
                const int n = _wtoi(value.c_str());
                g_set.threads = n >= 2 && n <= 8 ? n : 0;
            }
            else if (sameText(key, L"extra_files"))
                g_set.extraFiles = value;
        }
        while (g_set.envText.ends_with(L"\r\n\r\n"))
            g_set.envText.resize(g_set.envText.size() - 2);
    }

    // What must not be in a file that a player sends: folder, user and computer names.
    Cleaner makeCleaner()
    {
        Cleaner c;
        c.folder(g_dir.root, "<game folder>");
        for (const wstring &image : g_set.image)
            if (const size_t slash = image.find_last_of(L"\\/"); slash != wstring::npos)
                c.folder(image.substr(0, slash), "<disc folder>");
        const wstring profile = envVar(L"USERPROFILE");
        c.folder(profile, "<user>");
        c.name(profile.substr(profile.find_last_of(L'\\') + 1), "<user>"); // npos + 1 = 0
        wchar_t name[512] = {};
        DWORD size = 512;
        if (GetUserNameW(name, &size))
            c.name(name, "<user>");
        for (const COMPUTER_NAME_FORMAT f : {ComputerNameNetBIOS, ComputerNameDnsHostname, ComputerNameDnsFullyQualified})
            if (size = 512; GetComputerNameExW(f, name, &size))
                c.name(name, "<computer>");
        return c;
    }

    bool writeAll(HANDLE h, const std::string &bytes)
    {
        DWORD wrote = 0;
        return WriteFile(h, bytes.data(), DWORD(bytes.size()), &wrote, nullptr) && wrote == bytes.size();
    }

    std::string settingsText()
    {
        const auto image = [](const wstring &p) // images in the package folder may move with it
        { return startsWith(p, g_dir.root + L"\\") ? p.substr(g_dir.root.size() + 1) : p; };
        wstring envText = g_set.envText;
        if (envText.empty())
            envText = L"; For support only. NAME=value lines here are given to the game as environment\r\n"
                      L"; variables. They replace the launcher's own values. NAME= with nothing after it\r\n"
                      L"; removes the variable. Example (without the semicolon):\r\n"
                      L"; PS2X_AUDIO_TARGET_MS=250\r\n";
        return "\xef\xbb\xbf" + utf8(
            L"; Settings of SHC-Launcher. You can delete this file; your saves are not in it.\r\n"
            L"[launcher]\r\n"
            L"disc1_image=" + image(g_set.image[0]) + L"\r\n"
            L"disc2_image=" + image(g_set.image[1]) + L"\r\n"
            L"full_screen=" + (g_set.fullScreen ? L"1" : L"0") + L"\r\n"
            L"; auto, or 2 to 8\r\n"
            L"drawing_threads=" + (g_set.threads ? std::to_wstring(g_set.threads) : wstring(L"auto")) + L"\r\n"
            L"; For support only: more files to copy from the discs, for example BATTLE.BIN,*.PKB (* = everything)\r\n"
            L"extra_files=" + g_set.extraFiles + L"\r\n"
            L"\r\n"
            L"[env]\r\n" + envText);
    }

    bool saveSettings()
    {
        const wstring temp = g_dir.ini + L".new";
        const HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        const bool ok = writeAll(h, settingsText());
        CloseHandle(h);
        if (ok && MoveFileExW(temp.c_str(), g_dir.ini.c_str(), MOVEFILE_REPLACE_EXISTING))
            return true;
        DeleteFileW(temp.c_str());
        return false;
    }

    // ---- This PC --------------------------------------------------------------------------------
    bool testFail(const wchar_t *what)
    {
#ifdef SHC_TEST_HOOKS
        return envVar(L"SHCTEST_FAIL").find(what) != wstring::npos;
#else
        (void)what;
        return false;
#endif
    }

    struct Pc
    {
        RTL_OSVERSIONINFOW windows{sizeof(RTL_OSVERSIONINFOW)};
        wstring cpu;
        bool avx2 = false, fma = false, bmi2 = false;
        int cores = 1, threads = 1;
        uint64_t memory = 0;
        int workers() const { return g_set.threads ? g_set.threads : autoWorkers(cores, threads); }
    } g_pc;

    void readPc()
    {
        using RtlGetVersionFn = LONG(WINAPI *)(RTL_OSVERSIONINFOW *);
        if (const auto f = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))))
            f(&g_pc.windows);
        if (testFail(L"windows"))
            g_pc.windows.dwMajorVersion = 6;

        int r[4];
        __cpuid(r, 0);
        const int leaves = r[0];
        __cpuid(r, 1);
        const bool osSaves = (r[2] & (1 << 27)) && (r[2] & (1 << 28)) && (_xgetbv(0) & 6) == 6; // Windows keeps the AVX registers
        g_pc.fma = osSaves && (r[2] & (1 << 12));
        if (leaves >= 7)
        {
            __cpuidex(r, 7, 0);
            g_pc.avx2 = osSaves && (r[1] & (1 << 5));
            g_pc.bmi2 = (r[1] & (1 << 8)) != 0;
        }
        if (testFail(L"cpu"))
            g_pc.avx2 = g_pc.bmi2 = false;
        __cpuid(r, int(0x80000000));
        if (unsigned(r[0]) >= 0x80000004u)
        {
            char name[49] = {};
            for (int i = 0; i < 3; ++i)
                __cpuid(reinterpret_cast<int *>(name + 16 * i), int(0x80000002u + unsigned(i)));
            g_pc.cpu = trimmed(fromBytes(CP_ACP, 0, name, strlen(name)));
        }

        g_pc.threads = int(std::max<DWORD>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)));
        DWORD size = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &size);
        std::vector<uint8_t> info(size);
        if (size && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(info.data()), &size))
        {
            g_pc.cores = 0;
            for (DWORD at = 0; at < size; ++g_pc.cores)
                at += reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(info.data() + at)->Size;
        }

        if (testFail(L"cores"))
            g_pc.cores = 2;

        ULONGLONG kb = 0;
        MEMORYSTATUSEX mem{sizeof(mem)};
        GlobalMemoryStatusEx(&mem);
        g_pc.memory = GetPhysicallyInstalledSystemMemory(&kb) ? kb * 1024 : mem.ullTotalPhys;
        if (testFail(L"ram"))
            g_pc.memory = 2ull << 30;
    }

    bool vulkanThere()
    {
        if (testFail(L"vulkan"))
            return false;
        HMODULE m = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m)
            m = LoadLibraryExW((g_dir.game + L"\\vulkan-1.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m)
            FreeLibrary(m);
        return m != nullptr;
    }

    // The game needs Microsoft's C++ runtime 14.40 or newer (an older one stops it at the start). A copy beside SHC.exe
    // comes first, as Windows loads it.
    bool runtimeThere()
    {
        if (testFail(L"runtime"))
            return false;
        wchar_t system[MAX_PATH] = {};
        GetSystemDirectoryW(system, MAX_PATH);
        for (const wchar_t *name : {L"msvcp140.dll", L"msvcp140_atomic_wait.dll", L"vcruntime140.dll", L"vcruntime140_1.dll"})
        {
            wstring path = g_dir.game + L"\\" + name;
            if (!fileExists(path))
                path = wstring(system) + L"\\" + name;
            const DWORD size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
            std::vector<uint8_t> data(size);
            VS_FIXEDFILEINFO *info = nullptr;
            UINT n = 0;
            if (size == 0 || !GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
                !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void **>(&info), &n) || info->dwFileVersionMS < MAKELONG(40, 14))
                return false;
        }
        return true;
    }

    // Empty = this PC can run the game.
    wstring pcProblem()
    {
        if (g_pc.windows.dwMajorVersion < 10)
            return L"The game needs Windows 10 or 11.";
        if (!g_pc.avx2 || !g_pc.fma || !g_pc.bmi2)
        {
            wstring lacks;
            for (const auto &[has, name] : {std::pair{g_pc.avx2, L"AVX2"}, {g_pc.fma, L"FMA"}, {g_pc.bmi2, L"BMI2"}})
                if (!has)
                    lacks += (lacks.empty() ? L"" : L", ") + wstring(name);
            return L"The processor of this PC is too old for the game (missing: " + lacks +
                   L"). It needs an Intel Core of the 4th generation, an AMD Ryzen, or newer.";
        }
        if (!vulkanThere())
            return L"Vulkan was not found on this PC. Please install the newest driver for your graphics card and try again.";
        if (!runtimeThere())
            return L"The Microsoft Visual C++ runtime is missing or too old. Please install it from Microsoft and try again:\n"
                   L"https://aka.ms/vs/17/release/vc_redist.x64.exe";
        return {};
    }

    wstring registryText(const wchar_t *name)
    {
        wchar_t text[128] = {};
        DWORD size = sizeof(text);
        RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", name, RRF_RT_REG_SZ, nullptr, text, &size);
        return text;
    }

    wstring graphicsAdapters()
    {
        wstring out;
        IDXGIFactory1 *factory = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))))
            return L"[launcher] graphics: unknown\n";
        IDXGIAdapter1 *adapter = nullptr;
        bool amd = false;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; ++i)
        {
            DXGI_ADAPTER_DESC1 d{};
            adapter->GetDesc1(&d);
            LARGE_INTEGER v{};
            wstring driver;
            if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v)))
                driver = L", driver " + std::to_wstring(HIWORD(v.HighPart)) + L"." + std::to_wstring(LOWORD(v.HighPart)) + L"." +
                         std::to_wstring(HIWORD(v.LowPart)) + L"." + std::to_wstring(LOWORD(v.LowPart));
            amd |= d.VendorId == 0x1002 && !testFail(L"amd");
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
                out += L"[launcher] graphics: " + wstring(d.Description) + L", " + std::to_wstring(d.DedicatedVideoMemory >> 20) + L" MB" + driver + L"\n";
            adapter->Release();
        }
        factory->Release();
        if (out.empty())
            out = L"[launcher] graphics: none found\n";
        return amd ? out : out + L"[launcher] no AMD graphics chip: the processor does all the drawing (normal, full speed)\n";
    }

    // ---- Only one at a time ---------------------------------------------------------------------
    // A named mutex per package folder; only its existence counts, so any thread may hold it.
    struct Claim
    {
        HANDLE h = nullptr;
        ~Claim() { release(); }
        bool take(const wchar_t *what)
        {
            h = CreateMutexW(nullptr, FALSE, name(what).c_str());
            if (h && GetLastError() != ERROR_ALREADY_EXISTS)
                return true;
            release();
            return false;
        }
        void release()
        {
            if (h)
                CloseHandle(h);
            h = nullptr;
        }
        static wstring name(const wchar_t *what)
        {
            wstring path = finalPath(g_dir.root);
            CharLowerBuffW(path.data(), DWORD(path.size()));
            uint64_t hash = 14695981039346656037ull;
            for (const wchar_t c : path)
                hash = (hash ^ c) * 1099511628211ull;
            wchar_t text[64];
            swprintf_s(text, L"Local\\SHC-Launcher-%016llx-%s", hash, what);
            return text;
        }
    };

    // The game of this folder may still run although its launcher is gone.
    bool gameRuns()
    {
        const wstring own = finalPath(g_dir.exe());
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return false;
        bool runs = false;
        PROCESSENTRY32W e{sizeof(e)};
        for (BOOL ok = Process32FirstW(snap, &e); ok && !runs; ok = Process32NextW(snap, &e))
        {
            if (!sameText(e.szExeFile, kGameExe))
                continue;
            const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
            if (!p)
                continue;
            wstring path(32768, L'\0');
            DWORD size = DWORD(path.size());
            if (QueryFullProcessImageNameW(p, 0, path.data(), &size))
            {
                path.resize(size);
                runs = sameText(finalPath(path), own);
            }
            CloseHandle(p);
        }
        CloseHandle(snap);
        return runs;
    }

    // ---- The discs ------------------------------------------------------------------------------
    enum class Disc { None, Bad, NeedsCopy, Ready };
    struct DiscState
    {
        Disc state = Disc::None;
        wstring text = L"Not chosen yet.";
        std::vector<IsoFile> missing;
    };

    DiscState checkDisc(int n, const wstring &image)
    {
        DiscState s;
        if (image.empty())
            return s;
        const auto bad = [&](const wstring &text) { s.state = Disc::Bad; s.text = text; return s; };
        IsoInfo info;
        wstring error;
        if (!readDisc(image, info, error))
            return bad(error);
        if (info.disc != n)
            return bad(L"This is disc " + std::to_wstring(info.disc) + L". Please choose disc " + std::to_wstring(n) + L" here.");
        if (!ansiSafe(image) || image.size() > 255)
            return bad(L"The game cannot use this path: " + image + L". Please move the image to a folder with a short name in plain English letters.");
        std::vector<IsoFile> files;
        if (!filesToCopy(info, g_set.extraFiles, files, error))
            return bad(error);
        s.missing = missingFiles(files, g_dir.disc(n));
        s.state = s.missing.empty() ? Disc::Ready : Disc::NeedsCopy;
        s.text = s.missing.empty() ? L"Ready." : L"Some files must be copied from this image.";
        return s;
    }

    bool makeFolders()
    {
        return makeFolder(g_dir.saves + L"\\mc0") && makeFolder(g_dir.saves + L"\\mc1") && makeFolder(g_dir.logs) && makeFolder(g_dir.captures);
    }

    // Empty = the package folder is fine.
    wstring folderProblem()
    {
        if (!ansiSafe(g_dir.root))
            return L"The game cannot run in this folder, because its name has letters that the game cannot use:\n" + g_dir.root +
                   L"\nPlease move the whole folder to a simple place, for example C:\\Games\\SHC.";
        if (g_dir.root.size() > kMaxFolderLength)
            return L"The path of this folder is too long. Please move the whole folder to a shorter place, for example C:\\Games\\SHC.";
        if (!fileExists(g_dir.exe()))
            return L"The file game\\SHC.exe is missing. Please unpack the whole zip file and start the launcher from there.";
        if (!makeFolders())
            return L"The launcher cannot write to its folder. Please move the whole folder to a place where you can write, for example C:\\Games\\SHC.";
        return {};
    }

    // ---- Start of the game ----------------------------------------------------------------------
    struct NoCase
    {
        bool operator()(const wstring &a, const wstring &b) const { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN; }
    };

    struct Launch
    {
        wstring commandLine;
        std::map<wstring, wstring, NoCase> env;                // everything the game gets
        std::vector<std::pair<wstring, wstring>> set;          // what the launcher put there, in order
        std::vector<wstring> removed;                          // the player's own PS2X_/SHC_ variables
        wstring block() const
        {
            wstring out;
            for (const auto &[name, value] : env)
                out += name + L"=" + value + L'\0';
            return out + L'\0';
        }
    };

    bool prepare(int disc, bool disc2Ready, Launch &l, wstring &error)
    {
        l.commandLine = L"\"" + g_dir.exe() + L"\" \"" + g_dir.disc(1) + L"\\SLUS_210.41\"";

        wchar_t *all = GetEnvironmentStringsW();
        for (const wchar_t *p = all; p && *p; p += wcslen(p) + 1)
        {
            const wstring line = p;
            const size_t equals = line.find(L'=', 1); // names like "=C:" begin with one
            if (equals == wstring::npos)
                continue;
            const wstring name = line.substr(0, equals);
            if (startsWith(name, L"PS2X_") || startsWith(name, L"SHC_"))
                l.removed.push_back(name);
            else
                l.env[name] = line.substr(equals + 1);
        }
        if (all)
            FreeEnvironmentStringsW(all);

        auto &s = l.set;
        s.emplace_back(L"PS2X_CD_IMAGE", g_set.image[0]);
        if (disc2Ready)
        {
            s.emplace_back(L"PS2X_CD_IMAGE_2", g_set.image[1]);
            s.emplace_back(L"PS2X_CD_ROOT_2", g_dir.disc(2));
        }
        if (disc == 2)
            s.emplace_back(L"PS2X_START_DISC", L"2");
        s.emplace_back(L"PS2X_VULKAN_MC_ROOT", g_dir.saves + L"\\mc0");
        s.emplace_back(L"PS2X_GSDUMP", g_dir.captures + L"\\capture.bin");
        s.emplace_back(L"PS2X_GS_WORKERS", std::to_wstring(g_pc.workers()));
        static const wchar_t *const fixed[][2] = {
            {L"PS2X_GS_VULKAN", L"amd"},
            {L"PS2X_GS_THREAD", L"1"},
            {L"PS2X_GS_QUEUE", L"512"},
            {L"PS2X_GS_QUEUE_FORCE", L"4096"},
            {L"PS2X_GS_SMALL_RUN_PIXELS", L"2048"},
            {L"PS2X_GS_VULKAN_BATCH", L"0"},
            {L"PS2X_GS_BAND_SHIFT", L"4"},
            {L"PS2X_GSDUMP_HISTORY", L"0"},
            {L"PS2X_FRAME_PACE", L"0"},
            {L"PS2X_EE_TIMER_REALTIME", L"0"},
            {L"PS2X_IOP_TIMER_KEEP", L"1"},
            {L"PS2X_AUDIO_TARGET_MS", L"180"},
            {L"PS2X_AUDIO_STATS", L"1"},
            {L"PS2X_FRAME_RATE_LOG", L"1"},
            {L"PS2X_GS_PARSTATS", L"1"},
            {L"PS2X_ZONE_LOG", L"0"},
            {L"PS2X_MUSIC_STOP_LOG", L"1"},
            {L"PS2X_PANEL", L"never"}, // no debug panel on F1
            {L"PS2X_WINDOW", L"auto"},
        };
        for (const auto &f : fixed)
            s.emplace_back(f[0], f[1]);
        if (g_set.fullScreen)
            s.emplace_back(L"PS2X_FULLSCREEN", L"1");
        for (const auto &e : g_set.env)
            s.push_back(e);

        for (const auto &[name, value] : s)
        {
            if (value.empty())
                l.env.erase(name);
            else
                l.env[name] = value;
            if (!ansiSafe(value))
                return error = L"The game cannot use this path or value: " + value + L"\nPlease use only plain English letters (" + name + L").", false;
        }
        return true;
    }

    wstring timeText(const FILETIME &utc)
    {
        SYSTEMTIME u, t;
        FileTimeToSystemTime(&utc, &u);
        SystemTimeToTzSpecificLocalTime(nullptr, &u, &t);
        wchar_t text[32];
        swprintf_s(text, L"%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        return text;
    }

    std::vector<wstring> filesLike(const wstring &folder, const wchar_t *pattern)
    {
        std::vector<wstring> out;
        WIN32_FIND_DATAW d;
        const HANDLE h = FindFirstFileW((folder + L"\\" + pattern).c_str(), &d);
        if (h == INVALID_HANDLE_VALUE)
            return out;
        do
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                out.push_back(d.cFileName);
        while (FindNextFileW(h, &d));
        FindClose(h);
        std::sort(out.begin(), out.end());
        return out;
    }

    // game.log of the run before -> game-<date-time>.log; the newest kKeepLogs of those stay.
    // The F9 captures of the run before get their date too: the game counts from 1 at every start
    // and would write over them.
    void putAwayOldFiles()
    {
        WIN32_FILE_ATTRIBUTE_DATA a;
        const wstring log = g_dir.logs + L"\\game.log";
        if (GetFileAttributesExW(log.c_str(), GetFileExInfoStandard, &a))
        {
            const wstring base = g_dir.logs + L"\\game-" + timeText(a.ftLastWriteTime);
            wstring to = base + L".log";
            for (int i = 2; i < 100 && fileExists(to); ++i)
                to = base + L"-" + std::to_wstring(i) + L".log";
            MoveFileExW(log.c_str(), to.c_str(), 0);
        }
        std::vector<wstring> old = filesLike(g_dir.logs, L"game-*.log");
        std::erase_if(old, [](const wstring &n) { return !PathMatchSpecW(n.c_str(), L"game-????????-??????*.log"); });
        // The newest kKeepLogs stay, and of those only as many as fit into kKeepLogBytes (about 30 MB per hour of play).
        uint64_t sum = 0;
        for (size_t kept = 0, i = old.size(); i-- > 0;)
        {
            const wstring path = g_dir.logs + L"\\" + old[i];
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a))
                sum += (uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
            if (++kept > kKeepLogs || (kept > 1 && sum > kKeepLogBytes))
                DeleteFileW(path.c_str());
        }

        const std::vector<wstring> captures = filesLike(g_dir.captures, L"capture_*");
        if (!captures.empty() && GetFileAttributesExW((g_dir.captures + L"\\" + captures[0]).c_str(), GetFileExInfoStandard, &a))
            for (const wstring &c : captures)
                MoveFileExW((g_dir.captures + L"\\" + c).c_str(), (g_dir.captures + L"\\capture-" + timeText(a.ftLastWriteTime) + c.substr(7)).c_str(), 0);
    }

    std::string logHeader(const Launch &l)
    {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const auto &w = g_pc.windows;
        wchar_t memory[32];
        swprintf_s(memory, L"%.1f GB", double(g_pc.memory) / (1u << 30));
        wstring t = L"[launcher] SHC-Launcher " + wstring(TEXT(SHC_LAUNCHER_VERSION)) + L", " + timeText(now) + L"\n";
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExW(g_dir.exe().c_str(), GetFileExInfoStandard, &a))
            t += L"[launcher] game: " + std::to_wstring(a.nFileSizeLow) + L" bytes, " + timeText(a.ftLastWriteTime) + L"\n";
        t += L"[launcher] Windows " + std::to_wstring(w.dwMajorVersion == 10 && w.dwBuildNumber >= 22000 ? 11 : w.dwMajorVersion) + L" " +
             registryText(L"DisplayVersion") + L" (build " + std::to_wstring(w.dwBuildNumber) + L"), code page " + std::to_wstring(GetACP()) + L"\n";
        t += L"[launcher] processor: " + g_pc.cpu + L", " + std::to_wstring(g_pc.cores) + L" cores, " + std::to_wstring(g_pc.threads) + L" threads\n";
        t += L"[launcher] memory: " + wstring(memory) + L"\n" + graphicsAdapters();
        t += L"[launcher] settings: full screen " + wstring(g_set.fullScreen ? L"on" : L"off") + L", drawing threads " +
             (g_set.threads ? L"" : L"automatic = ") + std::to_wstring(g_pc.workers()) + L"\n";
        for (const auto &[name, value] : l.set)
            t += L"[launcher] " + name + L"=" + value + L"\n";
        return makeCleaner().clean(utf8(t));
    }

    void dryRun(const Launch &l)
    {
        // The other variables by name only: values may hold passwords, and players send this file.
        wstring t = L"command line: " + l.commandLine + L"\nworking folder: " + g_dir.game + L"\n\nset by the launcher:\n";
        for (const auto &[name, value] : l.set)
            t += name + L"=" + value + L"\n";
        t += L"\nremoved:\n";
        for (const wstring &name : l.removed)
            t += name + L"\n";
        t += L"\nPS2X_ and SHC_ variables the game gets:\n";
        for (const auto &[name, value] : l.env)
            if (startsWith(name, L"PS2X_") || startsWith(name, L"SHC_"))
                t += name + L"=" + value + L"\n";
        t += L"\nother variables the game gets (names only):\n";
        for (const auto &[name, value] : l.env)
            if (!startsWith(name, L"PS2X_") && !startsWith(name, L"SHC_") && name[0] != L'=')
                t += name + L"\n";
        t += L"\nfirst lines of the log:\n";
        const HANDLE h = CreateFileW((g_dir.logs + L"\\dry-run.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return;
        writeAll(h, makeCleaner().clean(utf8(t)) + logHeader(l));
        CloseHandle(h);
    }

    struct Running
    {
        Claim claim;
        HANDLE process = nullptr;
        HANDLE log = nullptr;
        DWORD id = 0;
        ULONGLONG since = 0;

        // Call when the process has ended. Cleans the log. Returns the exit code of the game.
        DWORD finish()
        {
            DWORD code = 0;
            GetExitCodeProcess(process, &code);
            wchar_t text[160];
            swprintf_s(text, L"[launcher] the game ended with code %lu (0x%08lX) after %llu s\n", code, code, (GetTickCount64() - since) / 1000);
            SetFilePointer(log, 0, nullptr, FILE_END);
            writeAll(log, utf8(text));
            CloseHandle(log);
            CloseHandle(process);
            process = log = nullptr;
            cleanLog(g_dir.logs + L"\\game.log", makeCleaner());
            claim.release();
            return code;
        }
        static wstring message(DWORD code)
        {
            wchar_t text[64];
            swprintf_s(text, code < 0x10000 ? L"%lu" : L"0x%08lX", code);
            return L"The game stopped with an error (code " + wstring(text) + L").\n\nPlease report this: press \"Make report file\" in the launcher and add that file to your report.\n(The log is logs\\game.log.)";
        }
    };

    bool createGame(const Launch &l, Running &run, wstring &error)
    {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        const HANDLE log = CreateFileW((g_dir.logs + L"\\game.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log == INVALID_HANDLE_VALUE)
            return error = L"The log file cannot be written: " + g_dir.logs + L"\\game.log", false;
        writeAll(log, logHeader(l));

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = log;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<uint8_t> attributes(size);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        HANDLE only[] = {log}; // nothing else is inherited
        if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size) ||
            !UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, only, sizeof(only), nullptr, nullptr))
        {
            CloseHandle(log);
            return error = L"The game cannot be started (Windows error " + std::to_wstring(GetLastError()) + L").", false;
        }
        wstring commandLine = l.commandLine, block = l.block();
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(g_dir.exe().c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, block.data(), g_dir.game.c_str(),
                                       &si.StartupInfo, &pi);
        const DWORD code = GetLastError();
        DeleteProcThreadAttributeList(si.lpAttributeList);
        if (!ok)
        {
            const wstring text = L"The game cannot be started (Windows error " + std::to_wstring(code) + L").";
            writeAll(log, utf8(L"[launcher] " + text + L"\n"));
            CloseHandle(log);
            error = text + (code == ERROR_VIRUS_INFECTED || code == ERROR_ACCESS_DENIED ? L" A virus scanner may have blocked game\\SHC.exe." : L"");
            return false;
        }
        CloseHandle(pi.hThread);
        AllowSetForegroundWindow(pi.dwProcessId);
        run.process = pi.hProcess;
        run.id = pi.dwProcessId;
        run.log = log;
        run.since = GetTickCount64();
        return true;
    }

    const wchar_t kBusy[] = L"The game or a launcher that copies files is already running from this folder.";
    const wchar_t kLowMemory[] = L"This PC has less than 4 GB of memory. The game may run badly or stop.";
    bool lowMemory() { return g_pc.memory < (4ull << 30) - (64ull << 20); }

    // All checks, then the start. dry: write logs\dry-run.txt instead. Returns kOk or another result.
    int play(int disc, bool dry, Running &run, wstring &error)
    {
        if (error = folderProblem(); !error.empty())
            return kFailed;
        if (error = pcProblem(); !error.empty())
            return kFailed;
        const DiscState one = checkDisc(1, g_set.image[0]), two = checkDisc(2, g_set.image[1]);
        if (one.state != Disc::Ready)
            return error = (disc == 2 ? L"Disc 2 also needs disc 1. Disc 1: " : L"Disc 1: ") + one.text, kFailed;
        if (disc == 2 && two.state != Disc::Ready)
            return error = L"Disc 2: " + two.text, kFailed;
        Launch l;
        if (!prepare(disc, two.state == Disc::Ready, l, error))
            return kFailed;
        if (dry)
            return dryRun(l), kOk;
        if (!run.claim.take(L"busy") || gameRuns())
        {
            run.claim.release();
            return error = kBusy, kAlreadyRunning;
        }
        cleanLog(g_dir.logs + L"\\game.log", makeCleaner()); // if the launcher was closed during the game before
        putAwayOldFiles();
        if (!createGame(l, run, error))
        {
            run.claim.release();
            return kFailed;
        }
        return kOk;
    }

    // ---- The report file ------------------------------------------------------------------------
    // logs\report-<date-time>.zip: parts of the newest logs and settings.ini, without private names.
    bool makeReport(wstring &file, size_t &logs, wstring &error)
    {
        makeFolders();
        std::vector<wstring> names = filesLike(g_dir.logs, L"game-????????-??????*.log");
        if (fileExists(g_dir.logs + L"\\game.log"))
            names.push_back(L"game.log");
        if (names.size() > kReportLogs)
            names.erase(names.begin(), names.end() - kReportLogs);
        const Cleaner cleaner = makeCleaner();
        ZipWriter zip;
        std::string text;
        logs = 0;
        for (auto n = names.rbegin(); n != names.rend(); ++n)
            if (cleanExcerpt(g_dir.logs + L"\\" + *n, cleaner, text))
            {
                zip.add(utf8(*n), text);
                ++logs;
            }
        zip.add("settings.ini", cleaner.clean(settingsText()));

        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        file = g_dir.logs + L"\\report-" + timeText(now) + L".zip";
        const HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return error = L"The report file cannot be written: " + file, false;
        const bool ok = writeAll(h, zip.finish());
        CloseHandle(h);
        if (!ok)
        {
            DeleteFileW(file.c_str());
            error = L"The report file cannot be written. Is the disk full?";
        }
        return ok;
    }

    wstring reportText(const wstring &file, size_t logs)
    {
        return L"Made logs\\" + file.substr(file.find_last_of(L'\\') + 1) + L". In it: " +
               (logs == 0 ? wstring(L"no logs yet") : logs == 1 ? wstring(L"the last log") : L"the last " + std::to_wstring(logs) + L" logs") +
               L" and your settings, without your user name and folders. No saves, captures or game files.";
    }

    // ---- The window -----------------------------------------------------------------------------
    enum : UINT { WM_COPY_DONE = WM_APP + 1 };
    HWND g_wnd;
    DiscState g_disc[2];
    Running g_run;
    bool g_minimised = false, g_memoryTold = false;
    std::thread g_copy;
    std::unique_ptr<Claim> g_copyClaim;
    int g_copying = 0; // the disc, 0 = none
    std::atomic<bool> g_cancel{false};
    std::atomic<uint64_t> g_done{0}, g_all{0};
    CopyResult g_copyResult;
    wstring g_copyError;

    void setText(int id, const wstring &text) { SetDlgItemTextW(g_wnd, id, text.c_str()); }
    int message(const wstring &text, UINT flags) { return MessageBoxW(g_wnd, text.c_str(), kTitle, flags); }

    void refresh()
    {
        const bool busy = g_copying || g_run.process;
        for (int i = 0; i < 2; ++i)
        {
            setText(IDC_PATH1 + i, g_set.image[i]);
            setText(IDC_STATE1 + i, g_disc[i].text);
            EnableWindow(GetDlgItem(g_wnd, IDC_BROWSE1 + i), !busy);
        }
        const bool one = g_disc[0].state == Disc::Ready, two = g_disc[1].state == Disc::Ready;
        EnableWindow(GetDlgItem(g_wnd, IDC_PLAY1), !busy && one);
        EnableWindow(GetDlgItem(g_wnd, IDC_PLAY2), !busy && one && two);
        const bool needs = g_disc[0].state == Disc::NeedsCopy || g_disc[1].state == Disc::NeedsCopy;
        setText(IDC_COPY, g_copying ? L"Cancel" : L"Copy files");
        ShowWindow(GetDlgItem(g_wnd, IDC_COPY), g_copying || (needs && !busy) ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(g_wnd, IDC_PROGRESS), g_copying ? SW_SHOW : SW_HIDE);

        wstring status;
        if (g_run.process)
            status = g_minimised ? L"The game is running." : L"The game is starting...";
        else if (g_copying)
            status = L"Copying files from disc " + std::to_wstring(g_copying) + L"...";
        else if (needs)
            status = L"Press \"Copy files\" to make the disc ready.";
        else if (g_disc[0].state == Disc::Bad || g_disc[1].state == Disc::Bad) // too long for the line above, maybe
            status = g_disc[0].state == Disc::Bad ? L"Disc 1: " + g_disc[0].text : L"Disc 2: " + g_disc[1].text;
        else if (one && two)
            status = L"Ready to play. Your saves are in the folder \"saves\".";
        else if (one)
            status = L"Disc 1 is ready to play. You need disc 2 for the second half of the game.";
        else if (two)
            status = L"Please choose the image of disc 1 too. The game always needs it.";
        else
            status = L"Please choose the images (.iso) of your two discs, USA version.";
        if (!busy && g_pc.cores < kEnoughCores)
            status += L"\nThis PC has fewer than 4 processor cores. The game will probably be too slow.";
        setText(IDC_STATUS, status);
    }

    void showProgress()
    {
        const uint64_t done = g_done, all = std::max<uint64_t>(1, g_all);
        SendDlgItemMessageW(g_wnd, IDC_PROGRESS, PBM_SETPOS, WPARAM(done * 1000 / all), 0);
        setText(IDC_STATUS, L"Copying files from disc " + std::to_wstring(g_copying) + L": " + std::to_wstring(done >> 20) + L" of " +
                                std::to_wstring((all + (1u << 20) - 1) >> 20) + L" MB");
    }

    // Copies for the first disc that needs it.
    void startCopy()
    {
        const int disc = g_disc[0].state == Disc::NeedsCopy ? 1 : g_disc[1].state == Disc::NeedsCopy ? 2 : 0;
        if (!disc || g_copying || g_run.process)
            return;
        auto claim = std::make_unique<Claim>();
        if (!claim->take(L"busy"))
        {
            message(kBusy, MB_ICONWARNING);
            return;
        }
        g_copyClaim = std::move(claim);
        g_copying = disc;
        g_cancel = false;
        g_done = g_all = 0;
        g_copy = std::thread(
            [disc, image = g_set.image[disc - 1], files = g_disc[disc - 1].missing, window = g_wnd]
            {
                g_copyResult = copyFiles(image, files, g_dir.disc(disc), g_cancel, [](uint64_t done, uint64_t all) { g_all = all; g_done = done; }, g_copyError);
                PostMessageW(window, WM_COPY_DONE, 0, 0);
            });
        SetTimer(g_wnd, 1, 200, nullptr);
        refresh();
    }

    void copyDone()
    {
        g_copy.join();
        KillTimer(g_wnd, 1);
        g_copyClaim.reset();
        const int disc = g_copying;
        g_copying = 0;
        g_disc[disc - 1] = checkDisc(disc, g_set.image[disc - 1]);
        refresh();
        if (g_copyResult == CopyResult::Failed)
            message(L"Disc " + std::to_wstring(disc) + L": " + g_copyError, MB_ICONERROR);
        else if (g_copyResult == CopyResult::Done)
            startCopy(); // the other disc
    }

    void browse(int disc)
    {
        wstring file(32768, L'\0');
        const wstring &now = g_set.image[disc - 1].empty() ? g_set.image[2 - disc] : g_set.image[disc - 1];
        const wstring folder = now.substr(0, now.empty() ? 0 : now.find_last_of(L'\\'));
        const wstring title = L"Choose the image of disc " + std::to_wstring(disc);
        OPENFILENAMEW o{sizeof(o)};
        o.hwndOwner = g_wnd;
        o.lpstrFilter = L"Disc images\0*.iso;*.bin;*.cue;*.chd;*.zst;*.cso\0All files\0*.*\0";
        o.lpstrFile = file.data();
        o.nMaxFile = DWORD(file.size());
        o.lpstrInitialDir = folder.empty() ? nullptr : folder.c_str();
        o.lpstrTitle = title.c_str();
        o.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&o))
            return;
        file.resize(wcslen(file.c_str()));
        const DiscState s = checkDisc(disc, file);
        if (s.state == Disc::Bad)
        {
            message(s.text, MB_ICONWARNING); // the choice before stays
            return;
        }
        g_set.image[disc - 1] = file;
        g_disc[disc - 1] = s;
        if (!saveSettings())
            message(L"The settings cannot be saved in " + g_dir.ini, MB_ICONWARNING);
        refresh();
        startCopy();
    }

    void pressPlay(int disc)
    {
        if (lowMemory() && !g_memoryTold)
        {
            g_memoryTold = true;
            message(kLowMemory, MB_ICONWARNING);
        }
        wstring error;
        if (play(disc, false, g_run, error) != kOk)
        {
            for (int i = 0; i < 2; ++i) // an image may have been moved
                g_disc[i] = checkDisc(i + 1, g_set.image[i]);
            refresh();
            message(error, MB_ICONERROR);
            return;
        }
        g_minimised = false;
        SetTimer(g_wnd, 2, 250, nullptr);
        refresh();
    }

    // While the game runs: out of the way once its window is there, back when it has ended.
    void watchGame()
    {
        if (WaitForSingleObject(g_run.process, 0) == WAIT_OBJECT_0)
        {
            KillTimer(g_wnd, 2);
            ShowWindow(g_wnd, SW_RESTORE);
            SetForegroundWindow(g_wnd);
            setText(IDC_STATUS, L"The game has ended. Preparing the log...");
            UpdateWindow(GetDlgItem(g_wnd, IDC_STATUS));
            const DWORD code = g_run.finish();
            refresh();
            if (code)
            {
                setText(IDC_STATUS, L"The game stopped with an error. The log file is logs\\game.log.");
                message(Running::message(code), MB_ICONERROR);
            }
            return;
        }
        if (g_minimised)
            return;
        struct Find { DWORD id; bool found; } find{g_run.id, false};
        EnumWindows([](HWND w, LPARAM p) -> BOOL
        {
            auto &f = *reinterpret_cast<Find *>(p);
            DWORD id = 0;
            GetWindowThreadProcessId(w, &id);
            f.found = id == f.id && IsWindowVisible(w);
            return !f.found;
        }, reinterpret_cast<LPARAM>(&find));
        if (find.found)
        {
            g_minimised = true;
            refresh();
            ShowWindow(g_wnd, SW_SHOWMINNOACTIVE);
        }
    }

    void openFolder(const wstring &path)
    {
        makeFolders();
        ShellExecuteW(g_wnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void pressReport()
    {
        wstring file, error;
        size_t logs = 0;
        if (!makeReport(file, logs, error))
        {
            message(error, MB_ICONERROR);
            return;
        }
        setText(IDC_STATUS, reportText(file, logs));
        ShellExecuteW(g_wnd, L"open", g_dir.logs.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void initWindow()
    {
        SetWindowTextW(g_wnd, kTitle);
        SetPropW(g_wnd, Claim::name(L"window").c_str(), g_wnd);
        const HINSTANCE self = GetModuleHandleW(nullptr);
        for (const int size : {ICON_BIG, ICON_SMALL})
            SendMessageW(g_wnd, WM_SETICON, WPARAM(size),
                         reinterpret_cast<LPARAM>(LoadImageW(self, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(size ? SM_CXICON : SM_CXSMICON),
                                                             GetSystemMetrics(size ? SM_CYICON : SM_CYSMICON), 0)));
        SendDlgItemMessageW(g_wnd, IDC_PROGRESS, PBM_SETRANGE32, 0, 1000);
        const HWND combo = GetDlgItem(g_wnd, IDC_THREADS);
        const wstring automatic = L"Automatic (" + std::to_wstring(autoWorkers(g_pc.cores, g_pc.threads)) + L")";
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(automatic.c_str()));
        for (int i = 2; i <= 8; ++i)
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(std::to_wstring(i).c_str()));
        SendMessageW(combo, CB_SETCURSEL, WPARAM(g_set.threads ? g_set.threads - 1 : 0), 0);
        CheckDlgButton(g_wnd, IDC_FULLSCREEN, g_set.fullScreen ? BST_CHECKED : BST_UNCHECKED);
        for (int i = 0; i < 2; ++i)
            g_disc[i] = checkDisc(i + 1, g_set.image[i]);
        refresh();
        ShowWindow(g_wnd, SW_SHOW);
        startCopy();
    }

    INT_PTR CALLBACK windowProc(HWND w, UINT m, WPARAM wp, LPARAM)
    {
        switch (m)
        {
        case WM_INITDIALOG:
            g_wnd = w;
            initWindow();
            return TRUE;
        case WM_TIMER:
            if (wp == 1 && g_copying)
                showProgress();
            else if (wp == 2 && g_run.process)
                watchGame();
            return TRUE;
        case WM_COPY_DONE:
            copyDone();
            return TRUE;
        case WM_CLOSE:
            if (g_copying)
            {
                g_cancel = true;
                g_copy.join();
            }
            EndDialog(w, 0); // a running game goes on
            return TRUE;
        case WM_COMMAND:
            switch (LOWORD(wp))
            {
            case IDC_BROWSE1:
            case IDC_BROWSE2:
                browse(LOWORD(wp) - IDC_BROWSE1 + 1);
                return TRUE;
            case IDC_FULLSCREEN:
                g_set.fullScreen = IsDlgButtonChecked(w, IDC_FULLSCREEN) == BST_CHECKED;
                saveSettings();
                return TRUE;
            case IDC_THREADS:
                if (HIWORD(wp) == CBN_SELCHANGE)
                {
                    const auto i = int(SendDlgItemMessageW(w, IDC_THREADS, CB_GETCURSEL, 0, 0));
                    g_set.threads = i > 0 ? i + 1 : 0;
                    saveSettings();
                }
                return TRUE;
            case IDC_PLAY1:
            case IDC_PLAY2:
                if (IsWindowEnabled(GetDlgItem(w, LOWORD(wp)))) // Enter also gets here
                    pressPlay(LOWORD(wp) - IDC_PLAY1 + 1);
                return TRUE;
            case IDC_SAVES:
                openFolder(g_dir.saves);
                return TRUE;
            case IDC_LOGS:
                openFolder(g_dir.logs);
                return TRUE;
            case IDC_REPORT:
                pressReport();
                return TRUE;
            case IDC_COPY:
                if (g_copying)
                    g_cancel = true;
                else
                    startCopy();
                return TRUE;
            case IDCANCEL: // Esc does nothing; the X sends WM_CLOSE
                return TRUE;
            }
            return FALSE;
        }
        return FALSE;
    }

    int runWindow()
    {
        Claim window;
        if (!window.take(L"window")) // bring the open one to the front
        {
            static wstring prop = Claim::name(L"window");
            EnumWindows([](HWND w, LPARAM) -> BOOL
            {
                if (!GetPropW(w, prop.c_str()))
                    return TRUE;
                if (IsIconic(w))
                    ShowWindow(w, SW_RESTORE);
                SetForegroundWindow(w);
                return FALSE;
            }, 0);
            return kAlreadyRunning;
        }
        if (const wstring p = folderProblem(); !p.empty())
        {
            MessageBoxW(nullptr, p.c_str(), kTitle, MB_ICONERROR);
            return kFailed;
        }
        if (const wstring p = pcProblem(); !p.empty()) // the window still opens: folders, settings
            MessageBoxW(nullptr, p.c_str(), kTitle, MB_ICONWARNING);
        if (!fileExists(g_dir.ini))
            saveSettings();
        {
            Claim busy; // a log left behind when the launcher was closed during the game
            if (busy.take(L"busy") && !gameRuns())
                cleanLog(g_dir.logs + L"\\game.log", makeCleaner());
        }
        INITCOMMONCONTROLSEX c{sizeof(c), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS};
        InitCommonControlsEx(&c);
        return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_MAIN), nullptr, windowProc, 0) == -1 ? kFailed : kOk;
    }

    // ---- Command line ---------------------------------------------------------------------------
    // Texts go to the standard output if there is one (tests), else into a message box.
    void tell(const wstring &text, bool isError)
    {
        const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        if (out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN)
            writeAll(out, utf8(text) + "\n");
        else if (isError)
            MessageBoxW(nullptr, text.c_str(), kTitle, MB_ICONERROR);
    }

    int commandImport(int disc, const wstring &given)
    {
        if (const wstring p = folderProblem(); !p.empty() && fileExists(g_dir.exe()))
            return tell(p, true), kFailed;
        wchar_t full[32768];
        if (!GetFullPathNameW(given.c_str(), 32768, full, nullptr))
            return tell(L"This path is not valid.", true), kFailed;
        DiscState s = checkDisc(disc, full);
        if (s.state == Disc::Bad || s.state == Disc::None)
            return tell(L"Disc " + std::to_wstring(disc) + L": " + s.text, true), kFailed;
        const size_t count = s.missing.size();
        if (count)
        {
            Claim claim;
            if (!claim.take(L"busy"))
                return tell(kBusy, true), kAlreadyRunning;
            wstring error;
            if (copyFiles(full, s.missing, g_dir.disc(disc), g_cancel, [](uint64_t, uint64_t) {}, error) != CopyResult::Done)
                return tell(L"Disc " + std::to_wstring(disc) + L": " + error, true), kFailed;
        }
        g_set.image[disc - 1] = full;
        if (!saveSettings())
            return tell(L"The settings cannot be saved.", true), kFailed;
        tell(L"Disc " + std::to_wstring(disc) + L" is ready, " + std::to_wstring(count) + L" files copied.", false);
        return kOk;
    }

    int commandPlay(int disc, bool dry)
    {
        Running run;
        wstring error;
        if (lowMemory())
            tell(kLowMemory, false);
        if (const int result = play(disc, dry, run, error); result != kOk)
            return tell(error, true), result;
        if (dry)
            return tell(L"Written: logs\\dry-run.txt", false), kOk;
        WaitForSingleObject(run.process, INFINITE);
        const DWORD code = run.finish();
        if (code)
            tell(Running::message(code), true);
        return int(code);
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); // no DLLs from the launcher's own folder
    findFolders();
    loadSettings();
    readPc();

    int count = 0;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (count <= 1)
        return runWindow();
    const wstring what = args[1];
    const int disc = count > 2 && (wcscmp(args[2], L"1") == 0 || wcscmp(args[2], L"2") == 0) ? args[2][0] - L'0' : 0;
    if (what == L"--play" && disc && (count == 3 || (count == 4 && wcscmp(args[3], L"--dry-run") == 0)))
        return commandPlay(disc, count == 4);
    if (what == L"--report" && count == 2)
    {
        wstring file, error;
        size_t logs = 0;
        const bool ok = makeReport(file, logs, error);
        tell(ok ? reportText(file, logs) : error, !ok);
        return ok ? kOk : kFailed;
    }
    if (what == L"--import" && disc && count == 4)
        return commandImport(disc, args[3]);
    tell(L"SHC-Launcher.exe --play 1|2 [--dry-run]\nSHC-Launcher.exe --import 1|2 <disc image.iso>\nSHC-Launcher.exe --report", true);
    return kUsage;
}
