// BHD_Wind.asi
// Turns the wind vector into a per-tick horizontal acceleration for bullets.
//
// Target: DFBHD.exe (Delta Force: Black Hawk Down v1.5.0.5),
//         MD5 d6f51ad03ca62f040586b8b5e3ca8181
//
// Background:
//   The bullet mover calls the drag function FUN_00491930 every tick. For the
//   default projectile types drag == 0x10000, so the function returns early at
//   0x00491959 and the wind vector (0x00E19DC0 / 0x00E19DC4, 16.16 fixed) never
//   reaches bullet velocity. This plugin hooks the entry with a 5-byte jmp to a
//   private code cave that replays the original prologue, adds
//       vx += wind_x >> K   (instance+0x6C)
//       vy += wind_y >> K   (instance+0x70)
//   then jumps back to 0x00491937 and lets the original logic continue.
//
// The hook, the jump-back target and the wind globals are all computed from the
// real module base, so the plugin also works if the image is relocated.
//
// INI (BHD_Wind.ini next to this .asi):
//   [Options]
//   Enabled=1
//   TierK=5      ; wind = full wind / 2^K, 0..31

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>

static HINSTANCE g_self = NULL;
static wchar_t   g_dir[MAX_PATH] = { 0 };

static void build_paths(void)
{
    wchar_t file[MAX_PATH] = { 0 };
    GetModuleFileNameW(g_self, file, MAX_PATH);
    wchar_t* slash = wcsrchr(file, L'\\');
    if (slash) *slash = 0;
    lstrcpynW(g_dir, file, MAX_PATH);
}

static void log_line(const wchar_t* text)
{
    wchar_t path[MAX_PATH + 32];
    wsprintfW(path, L"%s\\BHD_Wind.log", g_dir);

    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;

    char buf[2048];
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, buf, (int)sizeof(buf) - 1, NULL, NULL);
    if (n > 1) {
        DWORD written = 0;
        SetFilePointer(h, 0, NULL, FILE_END);
        WriteFile(h, buf, (DWORD)(n - 1), &written, NULL);
    }
    CloseHandle(h);
}

static void logf(const wchar_t* fmt, ...)
{
    wchar_t text[1024];
    va_list ap;
    va_start(ap, fmt);
    wvsprintfW(text, fmt, ap);
    va_end(ap);
    log_line(text);
}

// RVAs: VA - image base 0x00400000
static const DWORD k_hook_rva   = 0x00091930; // FUN_00491930 entry
static const DWORD k_resume_rva = 0x00091937; // after the 7-byte prologue
static const DWORD k_wind_x_rva = 0x00A19DC0; // wind_x, 16.16 fixed
static const DWORD k_wind_y_rva = 0x00A19DC4; // wind_y, 16.16 fixed
static const SIZE_T k_prologue_len = 7;
static const BYTE k_prologue[7] = { 0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x4D, 0x08 };

static SIZE_T image_size(BYTE* base)
{
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

// Cave layout: 7-byte prologue + (mov5 + sar3 + add3) * 2 + jmp5 = 34 bytes
static DWORD build_cave(BYTE* cave, DWORD wind_x, DWORD wind_y, DWORD resume, int k)
{
    BYTE* p = cave;
    memcpy(p, k_prologue, k_prologue_len);
    p += k_prologue_len;

    for (int axis = 0; axis < 2; ++axis) {
        DWORD global = (axis == 0) ? wind_x : wind_y;
        BYTE  ofs    = (axis == 0) ? 0x6C : 0x70;

        *p++ = 0xA1;                       // mov eax,[imm32]
        memcpy(p, &global, 4);
        p += 4;
        *p++ = 0xC1; *p++ = 0xF8;          // sar eax,imm8
        *p++ = (BYTE)k;
        *p++ = 0x01; *p++ = 0x41; *p++ = ofs; // add [ecx+ofs],eax
    }

    DWORD rel = resume - (DWORD)(uintptr_t)(p + 5);
    *p++ = 0xE9;                           // jmp rel32
    memcpy(p, &rel, 4);
    p += 4;

    return (DWORD)(p - cave);
}

static BOOL apply_patch(int tier_k)
{
    BYTE* base = (BYTE*)GetModuleHandleW(NULL);
    if (!base) {
        logf(L"[wind] GetModuleHandle(NULL) failed, error=%lu\r\n", GetLastError());
        return FALSE;
    }

    SIZE_T size = image_size(base);
    if (!size) {
        logf(L"[wind] invalid PE headers, abort\r\n");
        return FALSE;
    }
    if ((SIZE_T)k_hook_rva + k_prologue_len > size) {
        logf(L"[wind] hook RVA outside image, abort\r\n");
        return FALSE;
    }

    BYTE* hook = base + k_hook_rva;
    if (hook[0] == 0xE9) {
        logf(L"[wind] hook already patched at %p, nothing to do\r\n", hook);
        return TRUE;
    }
    if (memcmp(hook, k_prologue, k_prologue_len) != 0) {
        logf(L"[wind] hook bytes mismatch at %p: %02X %02X %02X %02X %02X, abort\r\n",
             hook, hook[0], hook[1], hook[2], hook[3], hook[4]);
        return FALSE;
    }

    BYTE* cave = (BYTE*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                     PAGE_EXECUTE_READWRITE);
    if (!cave) {
        logf(L"[wind] VirtualAlloc failed, error=%lu\r\n", GetLastError());
        return FALSE;
    }

    DWORD wind_x = (DWORD)(uintptr_t)(base + k_wind_x_rva);
    DWORD wind_y = (DWORD)(uintptr_t)(base + k_wind_y_rva);
    DWORD resume = (DWORD)(uintptr_t)(base + k_resume_rva);

    DWORD cave_len = build_cave(cave, wind_x, wind_y, resume, tier_k);
    FlushInstructionCache(GetCurrentProcess(), cave, cave_len);

    DWORD old_protect = 0;
    if (!VirtualProtect(hook, 5, PAGE_EXECUTE_READWRITE, &old_protect)) {
        logf(L"[wind] VirtualProtect failed, error=%lu\r\n", GetLastError());
        return FALSE;
    }

    DWORD rel = (DWORD)(uintptr_t)cave - (DWORD)(uintptr_t)(hook + 5);
    hook[0] = 0xE9;
    memcpy(hook + 1, &rel, 4);

    VirtualProtect(hook, 5, old_protect, &old_protect);
    FlushInstructionCache(GetCurrentProcess(), hook, 5);

    logf(L"[wind] hooked %p -> cave %p (%lu bytes), K=%d, resume %p\r\n",
         hook, cave, cave_len, tier_k, (void*)(uintptr_t)resume);
    return TRUE;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        build_paths();

        wchar_t ini[MAX_PATH + 32];
        wsprintfW(ini, L"%s\\BHD_Wind.ini", g_dir);

        int enabled = GetPrivateProfileIntW(L"Options", L"Enabled", 1, ini);
        int tier_k  = GetPrivateProfileIntW(L"Options", L"TierK", 5, ini);

        if (!enabled) {
            log_line(L"[wind] disabled by BHD_Wind.ini (Enabled=0)\r\n");
            return TRUE;
        }
        if (tier_k < 0 || tier_k > 31) {
            logf(L"[wind] TierK=%d out of range, clamped to 0..31\r\n", tier_k);
            if (tier_k < 0) tier_k = 0;
            if (tier_k > 31) tier_k = 31;
        }
        apply_patch(tier_k);
    }
    return TRUE;
}
