// BHD_Dismember.cpp
// Runtime patcher for Delta Force: Black Hawk Down.
//
// The plugin makes organic characters lose a limb on every damaging hit,
// including hits on corpses. It applies the same byte patches as
// patch_bhd_dismember_anyhit.py, but in memory at load time.
//
// Tested against DFBHD.exe MD5 D6F51AD03CA62F040586B8B5E3CA8181.
// Configuration is read from BHD_Dismember.ini next to the .asi file.
//
// NoDismemberKey in the INI renames the "NoDismember" parser keyword, so
// existing NoDismember lines in items.def are ignored without editing it.

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <wchar.h>

namespace {

// Handler entries (used as build signature).
constexpr uint32_t RVA_AI_ENTRY = 0x2CA0;
constexpr uint32_t RVA_PL_ENTRY = 0x3080;

// AI handler FUN_00402CA0.
constexpr uint32_t RVA_AI_GATE1 = 0x2F0D;
constexpr uint32_t RVA_AI_GATE2 = 0x2F20;
constexpr uint32_t RVA_AI_DEAD = 0x2F29;
constexpr uint32_t RVA_AI_MASK = 0x2FAB;
constexpr uint32_t RVA_AI_CONT = 0x2FC0;
constexpr uint32_t RVA_AI_SKIP = 0x3005;
constexpr uint32_t RVA_AI_CAVE = 0x1E4A00;

// Player handler FUN_00403080.
constexpr uint32_t RVA_PL_GATE1 = 0x32A5;
constexpr uint32_t RVA_PL_GATE2 = 0x32B8;
constexpr uint32_t RVA_PL_DEAD = 0x32C1;
constexpr uint32_t RVA_PL_MASK = 0x3343;
constexpr uint32_t RVA_PL_CONT = 0x3358;
constexpr uint32_t RVA_PL_SKIP = 0x339D;
constexpr uint32_t RVA_PL_CAVE = 0x1E4A40;

// NULL-check fixes required when NoDismember is removed from items.def.
constexpr uint32_t RVA_FIX1_HOOK = 0xDA6A;
constexpr uint32_t RVA_FIX1_CAVE = 0x1E4932;
constexpr uint32_t RVA_FIX1_CONT = 0xDA7A;
constexpr uint32_t RVA_FIX2_HOOK = 0x2FC0;
constexpr uint32_t RVA_FIX2_CAVE = 0x1E4972;
constexpr uint32_t RVA_FIX2_CALL = 0x3C930;
constexpr uint32_t RVA_FIX2_CONT = 0x2FC5;
constexpr uint32_t RVA_FIX2_SKIP = 0x3005;

// Render-list predicate FUN_00409B90: dereferences entity->model without a
// NULL check. Extra debris entities make a NULL model reachable in that list.
constexpr uint32_t RVA_PRED_HOOK = 0x9B9C;
constexpr uint32_t RVA_PRED_CAVE = 0x1E4A80;

// LOD selection FUN_0040B830 reads model fields (+0x158/+0x156) without
// checking entity->model for NULL.
constexpr uint32_t RVA_LOD_HOOK = 0xB874;
constexpr uint32_t RVA_LOD_CAVE = 0x1E4AA0;
constexpr uint32_t RVA_LOD_RESUME = 0xB887;

// List search FUN_0040DB20 also compares model +0x13C without a NULL check.
constexpr uint32_t RVA_SEL_HOOK = 0xDB50;
constexpr uint32_t RVA_SEL_CAVE = 0x1E4AC0;
constexpr uint32_t RVA_SEL_CMP = 0xDB56;
constexpr uint32_t RVA_SEL_NEXT = 0xDB58;

// "NoDismember" keyword in the items.def parser (0x63AD74).
constexpr uint32_t RVA_NODIS_KEY = 0x23AD74;
constexpr size_t NODIS_KEY_CAP = 12;  // "NoDismember" + NUL

const uint8_t SIG_AI[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x38};
const uint8_t SIG_PL[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x3C};

const uint8_t GATE1[6] = {0x0F, 0x8F, 0xF2, 0x00, 0x00, 0x00};
const uint8_t GATE2[6] = {0x0F, 0x8F, 0xDF, 0x00, 0x00, 0x00};
const uint8_t DEADJ[6] = {0x0F, 0x85, 0xD6, 0x00, 0x00, 0x00};
const uint8_t MASK[6] = {0x8B, 0x86, 0x04, 0x01, 0x00, 0x00};
const uint8_t FIX1_ORIG[5] = {0x83, 0xB8, 0x3C, 0x01, 0x00};
const uint8_t FIX2_ORIG[5] = {0xE8, 0x6B, 0x99, 0x03, 0x00};
const uint8_t PRED_ORIG[7] = {0x83, 0xB8, 0x3C, 0x01, 0x00, 0x00, 0x7E};
const uint8_t LOD_ORIG[7] = {0x66, 0x8B, 0x88, 0x58, 0x01, 0x00, 0x00};
const uint8_t SEL_ORIG[6] = {0x39, 0x98, 0x3C, 0x01, 0x00, 0x00};

enum { PATCH_ERROR = -1, PATCH_ALREADY = 0, PATCH_APPLIED = 1 };

FILE* g_log = nullptr;

void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

bool Eq(const uint8_t* a, const uint8_t* b, size_t n) {
    return std::memcmp(a, b, n) == 0;
}

void PutRel32(uint8_t* dst, uint32_t target, uint32_t next) {
    int32_t rel = static_cast<int32_t>(target - next);
    std::memcpy(dst, &rel, 4);
}

// Mask logic plus "no new part" guard. 35 bytes.
void BuildMaskCave(uint8_t* p, uint32_t cave, uint32_t cont, uint32_t skip) {
    static const uint8_t head[] = {
        0x8B, 0x86, 0x04, 0x01, 0x00, 0x00,  // mov eax,[esi+0x104]
        0x8B, 0xC8,                          // mov ecx,eax
        0xF7, 0xD1,                          // not ecx
        0x23, 0xD9,                          // and ebx,ecx
        0x85, 0xDB,                          // test ebx,ebx
        0x74, 0x0E,                          // jz skip
        0x0B, 0xC3,                          // or eax,ebx
        0x56,                                // push esi
        0x89, 0x86, 0x04, 0x01, 0x00, 0x00   // mov [esi+0x104],eax
    };
    std::memcpy(p, head, sizeof(head));
    p[25] = 0xE9;
    PutRel32(p + 26, cont, cave + 30);
    p[30] = 0xE9;
    PutRel32(p + 31, skip, cave + 35);
}

// NULL check around the sibling object scan. 28 bytes.
void BuildFix1Cave(uint8_t* p, uint32_t cave, uint32_t cont) {
    static const uint8_t head[] = {
        0x85, 0xC0,                          // test eax,eax
        0x74, 0x13,                          // jz done
        0x81, 0xB8, 0x3C, 0x01, 0x00, 0x00,  // cmp dword [eax+0x13C],0x7E
        0x7E, 0x00, 0x00, 0x00,
        0x75, 0x07,                          // jne done
        0xC7, 0x45, 0xF8, 0x01, 0x00, 0x00, 0x00  // mov dword [ebp-8],1
    };
    std::memcpy(p, head, sizeof(head));
    p[23] = 0xE9;
    PutRel32(p + 24, cont, cave + 28);
}

// NULL check after spawning the debris copy. 22 bytes.
void BuildFix2Cave(uint8_t* p, uint32_t cave, uint32_t call, uint32_t cont, uint32_t skip) {
    p[0] = 0xE8;
    PutRel32(p + 1, call, cave + 5);
    p[5] = 0x85;
    p[6] = 0xC0;                           // test eax,eax
    p[7] = 0x74;
    p[8] = 0x05;                           // jz null
    p[9] = 0xE9;
    PutRel32(p + 10, cont, cave + 14);
    p[14] = 0x83;
    p[15] = 0xC4;
    p[16] = 0x04;                          // add esp,4
    p[17] = 0xE9;
    PutRel32(p + 18, skip, cave + 22);
}

// NULL-safe replacement for the model comparison in FUN_00409B90. 22 bytes.
void BuildPredicateCave(uint8_t* p) {
    static const uint8_t code[] = {
        0x85, 0xC0,                          // test eax,eax
        0x74, 0x0C,                          // jz  .not_special
        0x83, 0xB8, 0x3C, 0x01, 0x00, 0x00, 0x7E,  // cmp dword [eax+0x13C],0x7E
        0x75, 0x03,                          // jne .not_special
        0x33, 0xC0,                          // xor eax,eax
        0xC3,                                // ret
        0xB8, 0x01, 0x00, 0x00, 0x00,        // mov eax,1
        0xC3                                 // ret
    };
    std::memcpy(p, code, sizeof(code));
}

// NULL-safe LOD prefix for FUN_0040B830. Returns the default value (already
// in ST0) when the model pointer is NULL. 30 bytes.
void BuildLodCave(uint8_t* p, uint32_t cave, uint32_t resume) {
    static const uint8_t head[] = {
        0x85, 0xC0,                          // test eax,eax
        0x74, 0x18,                          // jz .null
        0x66, 0x8B, 0x88, 0x58, 0x01, 0x00, 0x00,  // mov cx,[eax+0x158]
        0x66, 0x81, 0xF9, 0xFF, 0xFF,        // cmp cx,0xFFFF
        0x66, 0x8B, 0x80, 0x56, 0x01, 0x00, 0x00,  // mov ax,[eax+0x156]
    };
    std::memcpy(p, head, sizeof(head));
    p[23] = 0xE9;
    PutRel32(p + 24, resume, cave + 28);
    p[28] = 0x5D;                            // pop ebp
    p[29] = 0xC3;                            // ret
}

// NULL-safe list search for FUN_0040DB20. A NULL model means "no match";
// the loop continues with the next entry. 20 bytes.
void BuildSelectorCave(uint8_t* p, uint32_t cave, uint32_t cmp_va, uint32_t next_va) {
    static const uint8_t head[] = {
        0x85, 0xC0,                    // test eax,eax
        0x74, 0x0B,                    // jz .next
        0x39, 0x98, 0x3C, 0x01, 0x00, 0x00,  // cmp [eax+0x13C],ebx
    };
    std::memcpy(p, head, sizeof(head));
    p[10] = 0xE9;
    PutRel32(p + 11, cmp_va, cave + 15);
    p[15] = 0xE9;
    PutRel32(p + 16, next_va, cave + 20);
}

int WriteNops(uint8_t* img, uint32_t rva, const uint8_t* expect, size_t len, const char* name) {
    uint8_t* p = img + rva;
    bool nops = true;
    for (size_t i = 0; i < len; ++i) {
        if (p[i] != 0x90) { nops = false; break; }
    }
    if (nops) {
        Log("[%s] already patched", name);
        return PATCH_ALREADY;
    }
    if (!Eq(p, expect, len)) {
        Log("[%s] unexpected bytes at 0x%X", name, rva);
        return PATCH_ERROR;
    }
    std::memset(p, 0x90, len);
    Log("[%s] patched", name);
    return PATCH_APPLIED;
}

int InstallHook(uint8_t* img, uint32_t hook_rva, const uint8_t* expect, size_t hook_len,
                uint32_t cave_rva, const uint8_t* cave, size_t cave_len, const char* name) {
    uint8_t* hook_ptr = img + hook_rva;
    uint8_t* cave_ptr = img + cave_rva;
    uint32_t hook_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(hook_ptr));
    uint32_t cave_addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(cave_ptr));

    uint8_t hook[8];
    std::memset(hook, 0x90, sizeof(hook));
    hook[0] = 0xE9;
    PutRel32(hook + 1, cave_addr, hook_addr + 5);

    if (Eq(hook_ptr, hook, hook_len) && Eq(cave_ptr, cave, cave_len)) {
        Log("[%s] already patched", name);
        return PATCH_ALREADY;
    }
    if (!Eq(hook_ptr, expect, hook_len)) {
        Log("[%s] unexpected hook bytes at 0x%X", name, hook_rva);
        return PATCH_ERROR;
    }
    for (size_t i = 0; i < cave_len; ++i) {
        if (cave_ptr[i] != 0x00 && cave_ptr[i] != cave[i]) {
            Log("[%s] code cave 0x%X is not empty", name, cave_rva);
            return PATCH_ERROR;
        }
    }
    std::memcpy(cave_ptr, cave, cave_len);
    std::memcpy(hook_ptr, hook, hook_len);
    Log("[%s] patched (cave 0x%X)", name, cave_rva);
    return PATCH_APPLIED;
}

int RenameNoDismember(uint8_t* img, const char* key) {
    if (img == nullptr || key == nullptr || key[0] == '\0') return PATCH_ALREADY;
    size_t len = std::strlen(key);
    if (len >= NODIS_KEY_CAP) {
        Log("NoDismemberKey is too long (max %u chars)", static_cast<unsigned>(NODIS_KEY_CAP - 1));
        return PATCH_ERROR;
    }
    uint8_t* p = img + RVA_NODIS_KEY;
    bool same = std::memcmp(p, key, len + 1) == 0;
    for (size_t i = len + 1; same && i < NODIS_KEY_CAP; ++i) {
        if (p[i] != 0) same = false;
    }
    if (same) {
        Log("NoDismember keyword already '%s'", key);
        return PATCH_ALREADY;
    }

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t page_mask = static_cast<uintptr_t>(si.dwPageSize) - 1;
    uint8_t* p0 = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(p) & ~page_mask);
    uint8_t* p1 = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(p) + NODIS_KEY_CAP + page_mask) & ~page_mask);
    DWORD old_prot = 0;
    if (!VirtualProtect(p0, static_cast<size_t>(p1 - p0), PAGE_EXECUTE_READWRITE, &old_prot)) {
        Log("NoDismember rename: VirtualProtect failed (%lu)", GetLastError());
        return PATCH_ERROR;
    }
    std::memset(p, 0, NODIS_KEY_CAP);
    std::memcpy(p, key, len);
    DWORD ignored = 0;
    VirtualProtect(p0, static_cast<size_t>(p1 - p0), old_prot, &ignored);
    FlushInstructionCache(GetCurrentProcess(), p0, static_cast<size_t>(p1 - p0));
    Log("NoDismember keyword -> '%s'", key);
    return PATCH_APPLIED;
}

int ApplyToImage(uint8_t* img, bool ai, bool player, bool alive) {    if (img == nullptr) return PATCH_ERROR;
    if (!Eq(img + RVA_AI_ENTRY, SIG_AI, sizeof(SIG_AI)) ||
        !Eq(img + RVA_PL_ENTRY, SIG_PL, sizeof(SIG_PL))) {
        Log("handler signatures not found, unsupported executable");
        return PATCH_ERROR;
    }

    const uint32_t base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(img));
    const uint32_t lo_rva = RVA_AI_GATE1;
    const uint32_t hi_rva = RVA_SEL_CAVE + 0x14;

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t page_mask = static_cast<uintptr_t>(si.dwPageSize) - 1;
    uint8_t* p0 = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(img) + lo_rva) & ~page_mask);
    uint8_t* p1 = reinterpret_cast<uint8_t*>(((reinterpret_cast<uintptr_t>(img) + hi_rva) + page_mask) & ~page_mask);
    const size_t prot_size = static_cast<size_t>(p1 - p0);

    DWORD old_prot = 0;
    if (!VirtualProtect(p0, prot_size, PAGE_EXECUTE_READWRITE, &old_prot)) {
        Log("VirtualProtect failed (%lu)", GetLastError());
        return PATCH_ERROR;
    }

    int applied = 0;
    int errors = 0;
    auto track = [&](int r) {
        if (r == PATCH_APPLIED) ++applied;
        else if (r < 0) ++errors;
    };

    uint8_t fix1[28];
    BuildFix1Cave(fix1, base + RVA_FIX1_CAVE, base + RVA_FIX1_CONT);
    track(InstallHook(img, RVA_FIX1_HOOK, FIX1_ORIG, 5, RVA_FIX1_CAVE, fix1, sizeof(fix1), "null-check 1"));

    uint8_t fix2[22];
    BuildFix2Cave(fix2, base + RVA_FIX2_CAVE, base + RVA_FIX2_CALL, base + RVA_FIX2_CONT, base + RVA_FIX2_SKIP);
    track(InstallHook(img, RVA_FIX2_HOOK, FIX2_ORIG, 5, RVA_FIX2_CAVE, fix2, sizeof(fix2), "null-check 2"));

    uint8_t pred[22];
    BuildPredicateCave(pred);
    track(InstallHook(img, RVA_PRED_HOOK, PRED_ORIG, 7, RVA_PRED_CAVE, pred, sizeof(pred), "render null-model guard"));

    uint8_t lod[30];
    BuildLodCave(lod, base + RVA_LOD_CAVE, base + RVA_LOD_RESUME);
    track(InstallHook(img, RVA_LOD_HOOK, LOD_ORIG, 7, RVA_LOD_CAVE, lod, sizeof(lod), "lod null-model guard"));

    uint8_t sel[20];
    BuildSelectorCave(sel, base + RVA_SEL_CAVE, base + RVA_SEL_CMP, base + RVA_SEL_NEXT);
    track(InstallHook(img, RVA_SEL_HOOK, SEL_ORIG, 6, RVA_SEL_CAVE, sel, sizeof(sel), "model list null-model guard"));

    if (ai) {
        if (alive) {
            track(WriteNops(img, RVA_AI_GATE1, GATE1, 6, "ai health gate 1"));
            track(WriteNops(img, RVA_AI_GATE2, GATE2, 6, "ai health gate 2"));
        } else {
            Log("ai health gates kept (AliveAnyHit=0)");
        }
        track(WriteNops(img, RVA_AI_DEAD, DEADJ, 6, "ai corpse gate"));
        uint8_t cave[35];
        BuildMaskCave(cave, base + RVA_AI_CAVE, base + RVA_AI_CONT, base + RVA_AI_SKIP);
        track(InstallHook(img, RVA_AI_MASK, MASK, 6, RVA_AI_CAVE, cave, sizeof(cave), "ai sever block"));
    }
    if (player) {
        if (alive) {
            track(WriteNops(img, RVA_PL_GATE1, GATE1, 6, "player health gate 1"));
            track(WriteNops(img, RVA_PL_GATE2, GATE2, 6, "player health gate 2"));
        } else {
            Log("player health gates kept (AliveAnyHit=0)");
        }
        track(WriteNops(img, RVA_PL_DEAD, DEADJ, 6, "player corpse gate"));
        uint8_t cave[35];
        BuildMaskCave(cave, base + RVA_PL_CAVE, base + RVA_PL_CONT, base + RVA_PL_SKIP);
        track(InstallHook(img, RVA_PL_MASK, MASK, 6, RVA_PL_CAVE, cave, sizeof(cave), "player sever block"));
    }

    DWORD ignored = 0;
    VirtualProtect(p0, prot_size, old_prot, &ignored);
    FlushInstructionCache(GetCurrentProcess(), p0, prot_size);

    Log("result: applied=%d errors=%d", applied, errors);
    if (errors != 0) return PATCH_ERROR;
    return applied != 0 ? PATCH_APPLIED : PATCH_ALREADY;
}

void BuildPathNextTo(HMODULE self, const wchar_t* name, wchar_t* out, DWORD cap) {
    DWORD n = GetModuleFileNameW(self, out, cap);
    if (n == 0 || n >= cap) {
        out[0] = L'\0';
        return;
    }
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) {
        slash[1] = L'\0';
    } else {
        out[0] = L'\0';
    }
    wcsncat_s(out, cap, name, _TRUNCATE);
}

DWORD WINAPI InitThread(LPVOID param) {
    HMODULE self = static_cast<HMODULE>(param);

    wchar_t ini_path[MAX_PATH];
    wchar_t log_path[MAX_PATH];
    BuildPathNextTo(self, L"BHD_Dismember.ini", ini_path, MAX_PATH);
    BuildPathNextTo(self, L"BHD_Dismember.log", log_path, MAX_PATH);

    if (log_path[0]) {
        g_log = _wfopen(log_path, L"w");
    }

    int ai = GetPrivateProfileIntW(L"Options", L"AiAnyHit", 1, ini_path);
    int player = GetPrivateProfileIntW(L"Options", L"PlayerAnyHit", 0, ini_path);
    int alive = GetPrivateProfileIntW(L"Options", L"AliveAnyHit", 1, ini_path);

    wchar_t key_w[64] = L"NoDismember";
    GetPrivateProfileStringW(L"Options", L"NoDismemberKey", L"NoDismember", key_w, 64, ini_path);
    char key_a[64] = {0};
    WideCharToMultiByte(CP_ACP, 0, key_w, -1, key_a, sizeof(key_a), nullptr, nullptr);

    wchar_t host[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, host, MAX_PATH);
    Log("host: %ls", host);
    Log("config: AiAnyHit=%d PlayerAnyHit=%d AliveAnyHit=%d NoDismemberKey=\"%s\"", ai, player, alive, key_a);

    uint8_t* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    RenameNoDismember(base, key_a);
    int r = ApplyToImage(base, ai != 0, player != 0, alive != 0);
    if (r == PATCH_APPLIED) {
        Log("patch applied successfully");
    } else if (r == PATCH_ALREADY) {
        Log("nothing to do (already patched)");
    } else {
        Log("patch failed");
    }

    if (g_log) {
        fclose(g_log);
        g_log = nullptr;
    }
    return 0;
}

}  // namespace

// Exported for the offline test harness; DllMain uses the same routine.
extern "C" __declspec(dllexport) int __stdcall BHD_ApplyDismemberPatch(void* image_base,
                                                                      int ai_enabled,
                                                                      int player_enabled,
                                                                      int alive_enabled) {
    return ApplyToImage(reinterpret_cast<uint8_t*>(image_base), ai_enabled != 0, player_enabled != 0,
                        alive_enabled != 0);
}

extern "C" __declspec(dllexport) int __stdcall BHD_ApplyNoDismemberRename(void* image_base,
                                                                         const char* key) {
    return RenameNoDismember(reinterpret_cast<uint8_t*>(image_base), key);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&InitThread), &self);
        HANDLE thread = CreateThread(nullptr, 0, InitThread, self, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
