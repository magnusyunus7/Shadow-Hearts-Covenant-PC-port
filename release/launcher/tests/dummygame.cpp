// Stands in for game\SHC.exe in the tests: prints what it was given. DUMMY_CODE = exit code,
// DUMMY_MS = how long to stay, DUMMY_WINDOW=1 = open a small window meanwhile, DUMMY_CRASH=1.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
int main(int argc, char **argv)
{
    char dir[1024]; GetCurrentDirectoryA(1024, dir);
    printf("argc=%d\n", argc);
    for (int i = 0; i < argc; ++i) printf("argv[%d]=%s\n", i, argv[i]);
    printf("cwd=%s\nconsole window=%p\n", dir, (void *)GetConsoleWindow());
    for (int i = 0; environ[i]; ++i)
        if (!_strnicmp(environ[i], "PS2X_", 5) || !_strnicmp(environ[i], "SHC_", 4) || !_strnicmp(environ[i], "DUMMY", 5) || !_strnicmp(environ[i], "SYSTEMROOT", 10)) puts(environ[i]);
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : nullptr;
    printf("elf opens=%d\n", f != nullptr);
    const char *im = getenv("PS2X_CD_IMAGE"); FILE *g = im ? fopen(im, "rb") : nullptr;
    printf("image opens=%d\n", g != nullptr);
    const char *mc = getenv("PS2X_VULKAN_MC_ROOT");
    printf("card folder=%d\n", mc && GetFileAttributesA(mc) != INVALID_FILE_ATTRIBUTES);
    fflush(stdout);
    fprintf(stderr, "this line goes to stderr\n");
    if (const char *p = getenv("DUMMY_PRINT")) // the bytes of this file, DUMMY_TIMES times
    {
        static char buf[1 << 16]; FILE *q = fopen(p, "rb"); size_t n = q ? fread(buf, 1, sizeof buf, q) : 0;
        const char *t = getenv("DUMMY_TIMES"); _setmode(1, _O_BINARY);
        for (int i = t ? atoi(t) : 1; i > 0; --i) fwrite(buf, 1, n, stdout);
        fflush(stdout);
    }
    const char *ms = getenv("DUMMY_MS");
    if (getenv("DUMMY_WINDOW")) { Sleep(500); CreateWindowA("STATIC", "Dummy game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 300, 100, 0, 0, 0, 0); }
    if (ms) { DWORD end = GetTickCount() + atoi(ms); MSG m; while (GetTickCount() < end) { while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&m); Sleep(20); } }
    if (getenv("DUMMY_CRASH")) *(volatile int *)0 = 1;
    const char *code = getenv("DUMMY_CODE");
    return code ? atoi(code) : 0;
}
