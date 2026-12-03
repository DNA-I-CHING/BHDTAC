// BHD_NVGColor.asi - runtime night-vision color modifier for DFBHD.exe
// Loaded by the bundled dinput8.dll ASI loader from <game>\scripts\*.asi.
//
// INI (next to the .asi):
//   [General] Log=1
//   [NVG] Enabled=1
//         Color=FF5533
//
// The game's NVG effect is a ps.1.1 shader source text embedded at
// VA 0x64F8D4, plus six fixed-function fallback D3DCOLOR immediates.
// Both are rewritten in memory before the shader is assembled.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

static const uint32_t kShaderRva = 0x0064F8D4 - 0x00400000; // 0x24F8D4

struct ColorPatch {
    uint32_t rva;
    uint32_t original;
    double level; // original GREEN / 0xFF
};

static const ColorPatch kColorPatches[] = {
    {0x0052BE16 - 0x00400000, 0xFF408040, 0x80 / 255.0},
    {0x0052C7EA - 0x00400000, 0xFF408040, 0x80 / 255.0},
    {0x0052BE77 - 0x00400000, 0xFF084808, 0x48 / 255.0},
    {0x0052C854 - 0x00400000, 0xFF084808, 0x48 / 255.0},
    {0x0052BEBB - 0x00400000, 0xFF308030, 0x80 / 255.0},
    {0x0052BEB3 - 0x00400000, 0xFF30FF30, 1.0},
};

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

static void GetIniString(const wchar_t* section, const wchar_t* key, wchar_t* out, size_t count) {
    out[0] = 0;
    GetPrivateProfileStringW(section, key, L"", out, (DWORD)count, g_iniPath);
}

static void InitPaths(HMODULE self) {
    wchar_t dir[MAX_PATH] = {0};
    GetModuleFileNameW(self, dir, MAX_PATH);
    wchar_t* p = wcsrchr(dir, L'\\');
    if (p) *p = 0;
    swprintf_s(g_iniPath, MAX_PATH, L"%ls\\BHD_NVGColor.ini", dir);

    wchar_t tmp[MAX_PATH] = {0};
    if (GetTempPathW(MAX_PATH, tmp) != 0)
        swprintf_s(g_logPath, MAX_PATH, L"%lsBHD_NVGColor.log", tmp);
}

static size_t ImageSize(uintptr_t base) {
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    if (dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return 0;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->OptionalHeader.SizeOfImage;
}

static bool ParseHexColor(const wchar_t* s, int& r, int& g, int& b) {
    while (*s == L' ' || *s == L'\t') ++s;
    if (*s == L'#') ++s;
    if (s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) s += 2;

    wchar_t buf[8] = {0};
    int n = 0;
    while (s[n] && n < 6 && iswxdigit(s[n])) {
        buf[n] = s[n];
        ++n;
    }
    if (n != 6 || iswxdigit(s[6])) return false;

    unsigned v = wcstoul(buf, nullptr, 16);
    r = (v >> 16) & 0xFF;
    g = (v >> 8) & 0xFF;
    b = v & 0xFF;
    return true;
}

static bool IsSpace(char c) {
    return c == ' ' || c == '\t';
}

static bool MatchDefLine(const std::string& line, char which, size_t& from) {
    size_t i = 0;
    while (i < line.size() && IsSpace(line[i])) ++i;
    if (line.compare(i, 3, "def") != 0) return false;
    i += 3;
    while (i < line.size() && IsSpace(line[i])) ++i;
    if (i + 2 > line.size() || line[i] != 'c' || line[i + 1] != which) return false;
    i += 2;
    while (i < line.size() && IsSpace(line[i])) ++i;
    if (i >= line.size() || line[i] != ',') return false;
    from = i + 1;
    return true;
}

struct NumberSpan {
    size_t start;
    size_t len;
};

static bool ParseThreeNumbers(const std::string& line, size_t from, NumberSpan out[3]) {
    size_t i = from;
    for (int k = 0; k < 3; ++k) {
        while (i < line.size() && (IsSpace(line[i]) || line[i] == ',')) ++i;
        size_t start = i;
        while (i < line.size() && ((line[i] >= '0' && line[i] <= '9') || line[i] == '.')) ++i;
        if (i == start) return false;
        out[k].start = start;
        out[k].len = i - start;

        while (i < line.size() && IsSpace(line[i])) ++i;
        if (k < 2) {
            if (i >= line.size() || line[i] != ',') return false;
            ++i;
        }
    }
    return true;
}

static bool FitNumber(double v, size_t width, std::string& out) {
    char buf[64];
    const char* formats[] = {"%.2f", "%.1f", "%.0f"};
    for (const char* fmt : formats) {
        snprintf(buf, sizeof(buf), fmt, v);
        size_t n = strlen(buf);
        if (n <= width) {
            out.assign(buf);
            out.append(width - n, ' ');
            return true;
        }
    }
    return false;
}

static bool RewriteDefLine(std::string& line, char which, int r, int g, int b) {
    size_t from = 0;
    if (!MatchDefLine(line, which, from)) return false;

    NumberSpan spans[3];
    if (!ParseThreeNumbers(line, from, spans)) return false;

    double vals[3];
    if (which == '1') {
        vals[0] = r * 0.9 / 255.0;
        vals[1] = g * 0.9 / 255.0;
        vals[2] = b * 0.9 / 255.0;
    } else {
        vals[0] = r * 0.2 / 255.0;
        vals[1] = g * 0.2 / 255.0;
        vals[2] = b * 0.2 / 255.0;
    }

    for (int k = 0; k < 3; ++k) {
        std::string rep;
        if (!FitNumber(vals[k], spans[k].len, rep)) return false;
        line.replace(spans[k].start, spans[k].len, rep);
    }
    return true;
}

static bool PatchShader(uintptr_t base, size_t isize, int r, int g, int b) {
    if ((size_t)kShaderRva + 512 > isize) return false;

    const char* p = (const char*)(base + kShaderRva);
    const char* nul = (const char*)memchr(p, 0, 512);
    if (!nul) return false;

    std::string text(p, (size_t)(nul - p));
    if (text.find("ps.1.1") == std::string::npos) return false;
    if (text.find("def c1") == std::string::npos || text.find("def c2") == std::string::npos)
        return false;

    std::vector<std::string> lines;
    size_t pos = 0;
    while (true) {
        size_t e = text.find("\r\n", pos);
        if (e == std::string::npos) {
            lines.push_back(text.substr(pos));
            break;
        }
        lines.push_back(text.substr(pos, e - pos));
        pos = e + 2;
    }

    bool hit1 = false;
    bool hit2 = false;
    for (std::string& line : lines) {
        if (RewriteDefLine(line, '1', r, g, b)) hit1 = true;
        else if (RewriteDefLine(line, '2', r, g, b)) hit2 = true;
    }
    if (!hit1 || !hit2) return false;

    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\r\n";
        out += lines[i];
    }
    if (out.size() != text.size()) return false;

    DWORD oldProt = 0;
    if (!VirtualProtect((LPVOID)(base + kShaderRva), out.size(), PAGE_READWRITE, &oldProt))
        return false;
    memcpy((void*)(base + kShaderRva), out.data(), out.size());
    DWORD tmp = 0;
    VirtualProtect((LPVOID)(base + kShaderRva), out.size(), oldProt, &tmp);
    return true;
}

static int PatchColors(uintptr_t base, size_t isize, int r, int g, int b) {
    int applied = 0;
    for (const ColorPatch& cp : kColorPatches) {
        if ((size_t)cp.rva + 4 > isize) continue;

        uintptr_t addr = base + cp.rva;
        uint32_t old = *(volatile uint32_t*)addr;
        if ((old & 0xFF000000) != 0xFF000000) {
            Log(L"0x%08X: unexpected value 0x%08X, skipped",
                (unsigned)(0x400000 + cp.rva), old);
            continue;
        }

        int nr = (int)(r * cp.level + 0.5);
        int ng = (int)(g * cp.level + 0.5);
        int nb = (int)(b * cp.level + 0.5);
        if (nr > 255) nr = 255;
        if (ng > 255) ng = 255;
        if (nb > 255) nb = 255;

        uint32_t value = 0xFF000000u | ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | (uint32_t)nb;

        DWORD oldProt = 0;
        if (!VirtualProtect((LPVOID)addr, 4, PAGE_EXECUTE_READWRITE, &oldProt)) {
            Log(L"0x%08X: VirtualProtect failed (%lu)",
                (unsigned)(0x400000 + cp.rva), GetLastError());
            continue;
        }
        *(volatile uint32_t*)addr = value;
        DWORD tmp = 0;
        VirtualProtect((LPVOID)addr, 4, oldProt, &tmp);
        FlushInstructionCache(GetCurrentProcess(), (LPCVOID)addr, 4);

        ++applied;
        Log(L"0x%08X: 0x%08X -> 0x%08X", (unsigned)(0x400000 + cp.rva), old, value);
    }
    return applied;
}

static int ApplyToBase(uintptr_t base, int r, int g, int b) {
    size_t isize = ImageSize(base);
    if (isize == 0) {
        Log(L"module is not a PE image");
        return 0;
    }

    bool shader = PatchShader(base, isize, r, g, b);
    int colors = PatchColors(base, isize, r, g, b);
    Log(L"shader=%d colors=%d", shader ? 1 : 0, colors);
    return (shader ? 1 : 0) + colors;
}

static DWORD WINAPI InitThread(LPVOID) {
    InitPaths(g_self);
    g_logEnabled = IniInt(L"General", L"Log", 1) != 0;

    HMODULE game = GetModuleHandleA(nullptr);
    Log(L"BHD_NVGColor loaded: base=%p ini=%ls", (void*)game, g_iniPath);

    if (!IniInt(L"NVG", L"Enabled", 1)) {
        Log(L"disabled by ini");
        return 0;
    }

    wchar_t color[32] = {0};
    GetIniString(L"NVG", L"Color", color, 32);
    if (!color[0]) {
        Log(L"Color is empty; nothing to do");
        return 0;
    }

    int r = 0, g = 0, b = 0;
    if (!ParseHexColor(color, r, g, b)) {
        Log(L"invalid Color='%ls' (expected 6 hex digits)", color);
        return 0;
    }
    if (r == 0 && g == 0 && b == 0) {
        Log(L"black (000000) is not allowed");
        return 0;
    }

    Log(L"config: Color=%ls (%d,%d,%d)", color, r, g, b);
    ApplyToBase((uintptr_t)game, r, g, b);
    return 0;
}

// Exported for offline testing: apply to any mapped image base.
extern "C" __declspec(dllexport) int __cdecl BHDNVG_ApplyToBase(void* base, const wchar_t* hex) {
    if (!base || !hex) return 0;
    int r = 0, g = 0, b = 0;
    if (!ParseHexColor(hex, r, g, b)) return 0;
    if (r == 0 && g == 0 && b == 0) return 0;
    return ApplyToBase((uintptr_t)base, r, g, b);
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
