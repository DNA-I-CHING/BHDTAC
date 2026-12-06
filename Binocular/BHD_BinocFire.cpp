// BHD_BinocFire.cpp
// Runtime (ASI) patch for Delta Force: Black Hawk Down.
// Target: DFBHD.exe (MD5 d6f51ad03ca62f040586b8b5e3ca8181)
//
// The player action handler FUN_00489CC0 aborts both fire actions while the
// binoculars are raised:
//
//   MOV AL,[0x0096C4B0]     ; binocular active flag
//   TEST AL,AL
//   JNZ  0x0048AA7A         ; return 1, weapon action ignored
//
// Patch sites (six-byte JNZ replaced with NOPs, no code cave needed):
//   0x00489F54  action 0x95 "Fire Weapon"
//   0x0048A01B  action 0x96 "Fire Weapon 2"
//
// Reload (0xD2), weapon slot switching (0xD1) and zoom changes (0xD3) keep
// their original binocular checks.
//
// When RemoveBinocularSway=1, FUN_00489860 is turned into a bare return and
// [0x0096C4B4]/[0x0096C4B8] are cleared. That removes the random yaw/pitch
// offset applied on every binocular raise, so the binocular center and the
// player aim ray stay on the crosshair direction.
//
// All game addresses are rebased through the main module base at runtime.
// Comments are English; log messages are Chinese.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#define BHD_IMAGE_BASE  0x00400000u
#define BINO_RANDOM_FN  0x00489860u   // writes the random binocular offsets
#define BINO_OFFSET_X   0x0096C4B4u
#define BINO_OFFSET_Y   0x0096C4B8u

static char  g_logPath[MAX_PATH] = { 0 };
static bool  g_logEnabled = true;
static DWORD g_delta = 0;

static void Log(const char* fmt, ...)
{
    if (!g_logEnabled || !g_logPath[0])
        return;
    FILE* f = NULL;
    if (fopen_s(&f, g_logPath, "a") != 0 || !f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void BuildLogPath(HMODULE module)
{
    char path[MAX_PATH] = { 0 };
    GetModuleFileNameA(module, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash)
        slash[1] = 0;
    else
        path[0] = 0;
    strcpy_s(g_logPath, path);
    strcat_s(g_logPath, "BHD_BinocFire.log");
}

static bool PatchToNops(const char* name, unsigned int addr,
                        const unsigned char* expected, size_t size)
{
    unsigned char* target = (unsigned char*)(addr + g_delta);

    if (memcmp(target, expected, size) != 0) {
        Log("[BHD_BinocFire] %s: byte mismatch at 0x%08X, skipped", name, addr);
        return false;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[BHD_BinocFire] %s: VirtualProtect failed: %lu", name, GetLastError());
        return false;
    }

    memset(target, 0x90, size);
    FlushInstructionCache(GetCurrentProcess(), target, size);
    VirtualProtect(target, size, oldProtect, &oldProtect);

    Log("[BHD_BinocFire] %s: patched at 0x%08X", name, addr);
    return true;
}

static bool PatchToRet(const char* name, unsigned int addr,
                       const unsigned char* expected, size_t size)
{
    unsigned char* target = (unsigned char*)(addr + g_delta);

    if (memcmp(target, expected, size) != 0) {
        Log("[BHD_BinocFire] %s: byte mismatch at 0x%08X, skipped", name, addr);
        return false;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[BHD_BinocFire] %s: VirtualProtect failed: %lu", name, GetLastError());
        return false;
    }

    target[0] = 0xC3;   // ret, the function has no arguments and no cleanup
    FlushInstructionCache(GetCurrentProcess(), target, size);
    VirtualProtect(target, size, oldProtect, &oldProtect);

    Log("[BHD_BinocFire] %s: patched at 0x%08X", name, addr);
    return true;
}

static bool ClearBinocularOffsets(void)
{
    unsigned char* target = (unsigned char*)(BINO_OFFSET_X + g_delta);

    DWORD oldProtect = 0;
    if (!VirtualProtect(target, 8, PAGE_READWRITE, &oldProtect)) {
        Log("[BHD_BinocFire] sway-clear: VirtualProtect failed: %lu", GetLastError());
        return false;
    }

    memset(target, 0, 8);   // BINO_OFFSET_X and BINO_OFFSET_Y are contiguous
    VirtualProtect(target, 8, oldProtect, &oldProtect);

    Log("[BHD_BinocFire] sway-clear: offsets zeroed");
    return true;
}

static void LoadConfigAndApply(HMODULE module)
{
    char iniPath[MAX_PATH] = { 0 };
    GetModuleFileNameA(module, iniPath, MAX_PATH);
    char* dot = strrchr(iniPath, '.');
    if (dot && _stricmp(dot, ".asi") == 0) {
        strcpy_s(dot, 5, ".ini");
    } else {
        strcat_s(iniPath, ".ini");
    }

    g_logEnabled = GetPrivateProfileIntA("Options", "Log", 1, iniPath) != 0;

    if (GetPrivateProfileIntA("Options", "AllowFireWhileBinoculars", 1, iniPath)) {
        // Original bytes: JNZ 0x0048AA7A (shared "return 1" epilogue).
        static const unsigned char kExpFire1[6] = { 0x0F, 0x85, 0x20, 0x0B, 0x00, 0x00 };
        static const unsigned char kExpFire2[6] = { 0x0F, 0x85, 0x59, 0x0A, 0x00, 0x00 };

        PatchToNops("fire-1", 0x00489F54, kExpFire1, sizeof(kExpFire1));
        PatchToNops("fire-2", 0x0048A01B, kExpFire2, sizeof(kExpFire2));
    } else {
        Log("[BHD_BinocFire] AllowFireWhileBinoculars=0, fire gates untouched");
    }

    if (GetPrivateProfileIntA("Options", "RemoveBinocularSway", 1, iniPath)) {
        // Original prologue: PUSH EBP; MOV EBP,ESP; SUB ESP,8
        static const unsigned char kExpRandom[3] = { 0x55, 0x8B, 0xEC };
        ClearBinocularOffsets();
        PatchToRet("sway-random", BINO_RANDOM_FN, kExpRandom, sizeof(kExpRandom));
    } else {
        Log("[BHD_BinocFire] RemoveBinocularSway=0, random offset kept");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);

        HMODULE mainModule = GetModuleHandleA(NULL);
        if (mainModule)
            g_delta = (DWORD)(ULONG_PTR)mainModule - BHD_IMAGE_BASE;

        BuildLogPath(module);
        LoadConfigAndApply(module);
    }
    return TRUE;
}
