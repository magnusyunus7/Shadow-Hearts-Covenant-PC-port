// t.exe <variant> <secs>: shows a 640x448 picture at 60 fps as the game does; prints the processor time of every thread that used some
#include "raylib.h"
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#define A extern "C" __declspec(dllimport)
A void *__stdcall GetCurrentProcess(); A unsigned __stdcall GetCurrentProcessId(); A int __stdcall SetProcessAffinityMask(void *, unsigned long long);
A void *__stdcall wglGetProcAddress(const char *); A void __stdcall glFinish(); A void __stdcall glFlush(); A void __stdcall glEnable(unsigned); A const unsigned char *__stdcall glGetString(unsigned);
struct TE { unsigned sz, u, tid, pid; long bp, dp; unsigned fl; };
A void *__stdcall CreateToolhelp32Snapshot(unsigned, unsigned); A int __stdcall Thread32First(void *, TE *); A int __stdcall Thread32Next(void *, TE *); A void *__stdcall OpenThread(unsigned, int, unsigned);
A int __stdcall QueryThreadCycleTime(void *, unsigned long long *); A int __stdcall CloseHandle(void *);
extern "C" { void glfwWindowHint(int, int); void glfwSwapInterval(int); }
#include <map>
static std::map<unsigned, unsigned long long> snap() { std::map<unsigned, unsigned long long> m; void *s = CreateToolhelp32Snapshot(4, 0); TE e{}; e.sz = sizeof e; for (int ok = Thread32First(s, &e); ok; ok = Thread32Next(s, &e)) if (e.pid == GetCurrentProcessId()) { void *h = OpenThread(0x40, 0, e.tid); unsigned long long c = 0; QueryThreadCycleTime(h, &c); CloseHandle(h); m[e.tid] = c; } CloseHandle(s); return m; }
int main(int n, char **v)
{
    std::string k = v[1]; int secs = atoi(v[2]); auto has = [&](char c) { return k.find(c) != std::string::npos; };
    SetTraceLogLevel(LOG_WARNING); SetConfigFlags(FLAG_WINDOW_RESIZABLE | (has('v') ? FLAG_VSYNC_HINT : 0)); 
    if (has('a')) SetProcessAffinityMask(GetCurrentProcess(), 1);
    InitWindow(1280, 720, "test"); if (has('a')) SetProcessAffinityMask(GetCurrentProcess(), 0xFFFF);
    if (!has('u')) SetTargetFPS(60);
    if (has('d')) { glEnable(0x92E0); glEnable(0x8242); }
    std::vector<unsigned char> px(640 * 512 * 4, 90); Image im{px.data(), 640, 512, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8}; Texture2D t = LoadTextureFromImage(im);
    double t0 = GetTime(); std::map<unsigned, unsigned long long> a; int f = 0; double ta = 0;
    while (GetTime() - t0 < secs + 2) {
        if (a.empty() && GetTime() - t0 > 2) { a = snap(); f = 0; ta = GetTime(); }
        px[(f * 4096) % px.size()] ^= 255; if (!has('n')) UpdateTexture(t, px.data());
        BeginDrawing(); ClearBackground(BLACK); DrawTexturePro(t, {0, 0, 640, 448}, {80, 0, 1120, 720}, {0, 0}, 0, WHITE);
        if (has('l')) glFlush(); if (has('g')) glFinish();
        EndDrawing(); if (has('f')) glFinish(); ++f;
    }
    auto b = snap(); double d = GetTime() - ta; printf("%-4s fps %.1f cores:", v[1], f / d); std::multimap<double, unsigned> r; for (auto &x : b) if (a.count(x.first)) r.insert({-(double)(x.second - a[x.first]) / d / 3.2e9, x.first}); int i = 0; double all = 0; for (auto &x : r) all -= x.first;
    printf(" all %.3f |", all); for (auto &x : r) if (i++ < 4) printf(" %.3f%s", -x.first, x.second == 0 ? "" : ""); printf("  %s\n", glGetString(0x1F01)); return 0;
}
