// BHD_Sight.asi
// Allows scoped weapons to stay aimable while the player is moving.
//
// Target: DFBHD.exe (Delta Force: Black Hawk Down), MD5 d6f51ad03ca62f040586b8b5e3ca8181
//
// Background:
//   FUN_0052ce00 (VA 0x0052CE00) decides whether the current weapon may aim.
//   When the player's moving bit (entity+0x100 & 0x180000) is set, it calls the
//   "Sighted" accessor FUN_00488DC0; if that returns 0 the function fails.
//   Scoped weapons (weapon definition flags bit 0) therefore cannot aim while
//   moving. That failure is implemented by the short jump at VA 0x0052CE6A
//   (74 12 = JZ +0x12). Replacing those two bytes with NOPs removes only the
//   movement restriction and leaves every other aim rule untouched.
//
// Patch strategy:
//   1) Verify the two bytes at the fixed RVA 0x0012CE6A (image base 0x00400000).
//   2) If they do not match, scan the module for a unique 12-byte signature
//      (test eax,eax ; jz +0x12 ; call <scoped accessor> ; test eax,eax ; jnz +0x0B).
//   3) Only patch when the site is found exactly once; otherwise abort and log.
//
// INI (BHD_Sight.ini next to this .asi):
//   [Options]
//   ScopedMoveAim=1

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>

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
    wsprintfW(path, L"%s\\BHD_Sight.log", g_dir);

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

static const DWORD k_target_rva = 0x0012CE6A; // VA 0x0052CE6A - image base 0x00400000
static const BYTE  k_original[2] = { 0x74, 0x12 }; // JZ +0x12
static const BYTE  k_nop[2]      = { 0x90, 0x90 };

static SIZE_T image_size(BYTE* base)
{
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

static BYTE* find_target(BYTE* base, SIZE_T size)
{
    // Preferred: fixed RVA, confirmed by the surrounding instruction bytes.
    if ((SIZE_T)k_target_rva >= 2 && (SIZE_T)k_target_rva + 7 <= size) {
        BYTE* p = base + k_target_rva;
        const BYTE before[2] = { 0x85, 0xC0 };             // test eax,eax
        const BYTE after[5]  = { 0xE8, 0x1F, 0xBF, 0xF5, 0xFF }; // call FUN_00488d90
        if (p[0] == k_original[0] && p[1] == k_original[1] &&
            memcmp(p - 2, before, sizeof(before)) == 0 &&
            memcmp(p + 2, after, sizeof(after)) == 0)
            return p;
    }

    // Fallback: unique signature around the same decision site.
    static const BYTE pattern[] = {
        0x85, 0xC0,             // test eax,eax
        0x74, 0x12,             // jz  +0x12
        0xE8, 0x1F, 0xBF, 0xF5, 0xFF, // call FUN_00488d90
        0x85, 0xC0,             // test eax,eax
        0x75, 0x0B              // jnz +0x0B
    };

    BYTE* hit = NULL;
    int count = 0;
    for (SIZE_T i = 0; i + sizeof(pattern) <= size; ++i) {
        if (memcmp(base + i, pattern, sizeof(pattern)) == 0) {
            hit = base + i + 2; // points at the "74 12" jump
            ++count;
        }
    }
    if (count == 1) return hit;
    logf(L"[sight] signature scan: matches=%d (need exactly 1)\r\n", count);
    return NULL;
}

static BOOL apply_patch(void)
{
    BYTE* base = (BYTE*)GetModuleHandleW(NULL);
    if (!base) {
        logf(L"[sight] GetModuleHandle(NULL) failed, error=%lu\r\n", GetLastError());
        return FALSE;
    }

    wchar_t host[MAX_PATH] = { 0 };
    GetModuleFileNameW(NULL, host, MAX_PATH);
    logf(L"[sight] host module: %s\r\n", host);

    SIZE_T size = image_size(base);
    if (!size) {
        logf(L"[sight] invalid PE headers, abort\r\n");
        return FALSE;
    }

    BYTE* p = find_target(base, size);
    if (!p) {
        logf(L"[sight] target site not found (unexpected game build?), abort\r\n");
        return FALSE;
    }

    if (p[0] == k_nop[0] && p[1] == k_nop[1]) {
        logf(L"[sight] already patched at %p\r\n", p);
        return TRUE;
    }
    if (p[0] != k_original[0] || p[1] != k_original[1]) {
        logf(L"[sight] unexpected bytes at %p: %02X %02X, abort\r\n", p, p[0], p[1]);
        return FALSE;
    }

    DWORD old_protect = 0;
    if (!VirtualProtect(p, sizeof(k_nop), PAGE_EXECUTE_READWRITE, &old_protect)) {
        logf(L"[sight] VirtualProtect failed, error=%lu\r\n", GetLastError());
        return FALSE;
    }

    p[0] = k_nop[0];
    p[1] = k_nop[1];

    VirtualProtect(p, sizeof(k_nop), old_protect, &old_protect);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof(k_nop));

    logf(L"[sight] patched %p: 74 12 -> 90 90 (scoped weapons may aim while moving)\r\n", p);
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
        wsprintfW(ini, L"%s\\BHD_Sight.ini", g_dir);
        int enabled = GetPrivateProfileIntW(L"Options", L"ScopedMoveAim", 1, ini);

        if (!enabled) {
            log_line(L"[sight] disabled by BHD_Sight.ini (ScopedMoveAim=0)\r\n");
            return TRUE;
        }
        apply_patch();
    }
    return TRUE;
}
