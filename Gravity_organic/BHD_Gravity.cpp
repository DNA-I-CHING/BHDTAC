// BHD_Gravity.asi - runtime character-gravity modifier for DFBHD.exe
// Loaded by the bundled dinput8.dll ASI loader.
//
// INI (next to the .asi):
//   [General] Log=1
//   [Gravity] Enabled=1
//             Player=-0.003173828125   ; original
//             AI=-0.05078125           ; original
//
// Gravity is 16.16 fixed point, units/tick^2. 0 = zero gravity.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cwchar>

static const uint32_t kPlayerRva = 0x0047EBB3 - 0x00400000; // 0x7EBB3
static const uint32_t kAiRva     = 0x0047C488 - 0x00400000; // 0x7C488
static const uint32_t kImmOff    = 3;                        // 81 <modrm> 74 <imm32>

// test ... ; jne +7 ; add dword [reg+0x74], imm32
static const unsigned char kPlayerSig[] = {
    0xF7, 0xC1, 0x00, 0x00, 0x42, 0x00, 0x75, 0x07, 0x81, 0x43, 0x74
};
static const unsigned kPlayerSigDelta = 8;
static const unsigned char kAiSig[] = {
    0xF7, 0x46, 0x20, 0x00, 0x00, 0x42, 0x00, 0x75, 0x07, 0x81, 0x46, 0x74
};
static const unsigned kAiSigDelta = 9;

static HMODULE g_self = nullptr;
static wchar_t g_iniPath[MAX_PATH] = {0};
static wchar_t g_logPath[MAX_PATH] = {0};
static bool g_logEnabled = true;

static void Log(const wchar_t* fmt, ...) {
    wchar_t wbuf[1024];
    va_list ap;
    va_start(ap, fmt);
    vswprintf_s(wbuf, 1024, fmt, ap);
    va_end(ap);

    char u8[4096];
    int n = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, u8, sizeof(u8), nullptr, nullptr);
    if (n <= 0) return;

    OutputDebugStringA(u8);
    OutputDebugStringA("\n");

    if (!g_logEnabled || !g_logPath[0]) return;
    FILE* f = _wfopen(g_logPath, L"ab");
    if (f) {
        fwrite(u8, 1, strlen(u8), f);
        fputc('\n', f);
        fclose(f);
    }
}

static int IniInt(const wchar_t* section, const wchar_t* key, int def) {
    wchar_t buf[32] = {0};
    GetPrivateProfileStringW(section, key, L"", buf, 32, g_iniPath);
    if (!buf[0]) return def;
    return _wtoi(buf);
}

static double IniDouble(const wchar_t* section, const wchar_t* key, double def) {
    wchar_t buf[64] = {0};
    GetPrivateProfileStringW(section, key, L"", buf, 64, g_iniPath);
    if (!buf[0]) return def;
    wchar_t* end = nullptr;
    double v = wcstod(buf, &end);
    if (end == buf) return def;
    return v;
}

static void InitPaths(HMODULE self) {
    wchar_t dir[MAX_PATH] = {0};
    GetModuleFileNameW(self, dir, MAX_PATH);
    wchar_t* p = wcsrchr(dir, L'\\');
    if (p) *p = 0;
    swprintf_s(g_iniPath, MAX_PATH, L"%ls\\BHD_Gravity.ini", dir);

    wchar_t tmp[MAX_PATH] = {0};
    if (GetTempPathW(MAX_PATH, tmp) != 0)
        swprintf_s(g_logPath, MAX_PATH, L"%lsBHD_Gravity.log", tmp);
}

static size_t ImageSize(uintptr_t base) {
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    if (dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return 0;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

static uintptr_t FindSite(uintptr_t base, uint32_t rva,
                          const unsigned char* sig, size_t sigLen, size_t delta) {
    size_t isize = ImageSize(base);
    if (isize == 0) {
        Log(L"module is not a PE image");
        return 0;
    }

    const unsigned char* head = sig + sigLen - 3;
    if ((size_t)rva + 8 <= isize) {
        uintptr_t addr = base + rva;
        if (*(const unsigned char*)(addr) == head[0] &&
            *(const unsigned char*)(addr + 1) == head[1] &&
            *(const unsigned char*)(addr + 2) == head[2]) {
            return addr;
        }
    }

    for (size_t i = 0; i + sigLen <= isize; ++i) {
        if (memcmp((const void*)(base + i), sig, sigLen) == 0) {
            uintptr_t cand = base + i + delta;
            if ((size_t)(i + delta) + 3 <= isize &&
                *(const unsigned char*)(cand) == head[0] &&
                *(const unsigned char*)(cand + 1) == head[1] &&
                *(const unsigned char*)(cand + 2) == head[2]) {
                return cand;
            }
        }
    }
    return 0;
}

static bool WriteImm32(uintptr_t addr, int32_t value) {
    DWORD oldProt = 0;
    if (!VirtualProtect((LPVOID)addr, sizeof(int32_t), PAGE_EXECUTE_READWRITE, &oldProt)) {
        Log(L"VirtualProtect failed at %p (err=%lu)", (void*)addr, GetLastError());
        return false;
    }
    *(volatile int32_t*)addr = value;
    DWORD tmp = 0;
    VirtualProtect((LPVOID)addr, sizeof(int32_t), oldProt, &tmp);
    FlushInstructionCache(GetCurrentProcess(), (LPCVOID)addr, sizeof(int32_t));
    return true;
}

static int32_t ToFixed(double v) {
    double x = v * 65536.0;
    if (x >= 2147483647.0) return 2147483647;
    if (x <= -2147483648.0) return (int32_t)0x80000000;
    return (int32_t)(x >= 0 ? x + 0.5 : x - 0.5);
}

static int ApplyToBase(uintptr_t base, double player, double ai) {
    int applied = 0;

    uintptr_t p = FindSite(base, kPlayerRva, kPlayerSig, sizeof(kPlayerSig), kPlayerSigDelta);
    if (p) {
        int32_t v = ToFixed(player);
        if (WriteImm32(p + kImmOff, v)) {
            ++applied;
            Log(L"player gravity -> %d (%.6f)", v, player);
        }
    } else {
        Log(L"player gravity site not found (unsupported build?)");
    }

    uintptr_t a = FindSite(base, kAiRva, kAiSig, sizeof(kAiSig), kAiSigDelta);
    if (a) {
        int32_t v = ToFixed(ai);
        if (WriteImm32(a + kImmOff, v)) {
            ++applied;
            Log(L"AI gravity -> %d (%.6f)", v, ai);
        }
    } else {
        Log(L"AI gravity site not found (unsupported build?)");
    }

    return applied;
}

static DWORD WINAPI InitThread(LPVOID) {
    InitPaths(g_self);
    g_logEnabled = IniInt(L"General", L"Log", 1) != 0;

    HMODULE game = GetModuleHandleA(nullptr);
    Log(L"BHD_Gravity loaded: base=%p ini=%ls", (void*)game, g_iniPath);

    if (!IniInt(L"Gravity", L"Enabled", 1)) {
        Log(L"disabled by ini");
        return 0;
    }

    double player = IniDouble(L"Gravity", L"Player", -208.0 / 65536.0);
    double ai = IniDouble(L"Gravity", L"AI", -3328.0 / 65536.0);
    Log(L"config: Player=%.9f AI=%.9f", player, ai);
    int n = ApplyToBase((uintptr_t)game, player, ai);
    Log(L"applied %d patch(es)", n);
    return 0;
}

// Exported for offline testing: apply to any mapped image base.
extern "C" __declspec(dllexport) int __cdecl BHDG_ApplyToBase(void* base, double player, double ai) {
    if (!base) return 0;
    return ApplyToBase((uintptr_t)base, player, ai);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE t = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
