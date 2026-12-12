// ============================================================================
//  BHD_LoadoutAnywhere.cpp
//  Delta Force: Black Hawk Down —— 随时随地打开武器/装备选单（Loadout）
//
//  原理（静态分析结论）：
//    0x004E998F  打开例程（叶子函数，无参数、无栈帧）：
//        mov eax,[0x0096C290]        ; 当前玩家实体
//        mov dword [0x00AA82D8],1    ; loadout 界面激活标志
//        mov ecx,[eax+0x244]         ; 玩家当前 kit 索引
//        mov [0x00AA82D4],ecx        ; 界面用的 kit 索引
//        ... 若 DAT_009F2188==0（单机）额外调整两个控件 ...
//        jmp 0x004E9340              ; 重建候选列表 + 刷新控件可见性
//    0x004E9340  构建/刷新 loadout 界面的候选清单（60 个物品定义按
//                +0x288 分类：0=配件 1=主武器 2=副武器 3=额外/手雷）
//    0x004E9330  仅 return DAT_00AA82D8;（HUD 用它判断界面是否已开）
//    0x004E99F0  应用/关闭（mode==2 应用并重新发武器，mode==1 取消）
//    0x0051CC20  HUD 提示：靠进军械库时按绑定键显示 "SHIFT"
//
//  所以"只能在军械库附近"只存在于触发器一侧，界面本身不依赖军械库实体。
//  本插件不修改任何距离判定，而是自己在每帧渲染入口轮询按键，命中后
//  直接调用 0x004E998F —— 与玩家在军械库按 Shift 走的是同一条路径。
//
//  编译（x86）：
//    cl /nologo /LD /O2 /MT /EHsc /utf-8 /D_CRT_SECURE_NO_WARNINGS ^
//       BHD_LoadoutAnywhere.cpp /Fe:BHD_LoadoutAnywhere.asi
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "kernel32.lib")

// ---------------------------------------------------------------------------
// 硬编码地址（DFBHD.exe 基址 0x00400000 下的 VA）
// ---------------------------------------------------------------------------
static const DWORD IMAGE_BASE   = 0x00400000;

static const DWORD VA_RENDER    = 0x004B7110; // 每帧渲染主函数入口
static const DWORD VA_ENTRY     = 0x00425870; // 统一入口：SP→0x48B060，MP→网络命令 0x16
static const DWORD VA_TOGGLE    = 0x0048B060; // SP：开/关 overlay 菜单（含 loadout 初始化）
static const DWORD VA_OPENINIT  = 0x004E9990; // overlay 打开后运行的初始化（置标志+建列表）
static const DWORD VA_UICALL    = 0x004DC1F0; // 装载 .mnu 界面并执行回调
static const DWORD VA_CLOSE     = 0x004E99F0; // 应用/取消 loadout
static const DWORD VA_CLOSEOVL  = 0x004DC280; // 关闭 overlay：push "Startup"; ovl=0; unload
static const DWORD CLOSE_RESUME = 0x004DC285; // 窃取 5 字节（68 44 7D 64 00）之后
static const unsigned char CLOSE_PROLOG[5] = { 0x68, 0x44, 0x7D, 0x64, 0x00 };

static const DWORD VA_FLAG      = 0x00AA82D8; // loadout 界面激活标志
static const DWORD VA_OVERLAY   = 0x00A35594; // overlay 菜单是否激活（FUN_004DC2B0 的返回值）
static const DWORD VA_PLAYER    = 0x0096C290; // 当前玩家实体指针
static const DWORD VA_BIND      = 0x0062D0B4; // "Armory" 动作绑定记录

// 绑定记录布局（由 FUN_0045C2B0 / FUN_0045C5F0 反推，键码空间=Windows VK）
//   +0x04 uint  修饰标志：0x80=Alt 0x100=Ctrl 0x200=其它后缀
//   +0x10 short 主键 VK（0=未绑定键盘）
//   +0x12 short 鼠标键（1=L 2=R 0x10=中 0x400=滚上 0x800=滚下）
//   +0x16 short 组合前缀键 VK（0x10=Shift）
static const int REC_FLAGS = 0x04;
static const int REC_KEY   = 0x10;
static const int REC_MOUSE = 0x12;
static const int REC_MOD   = 0x16;

// 实体字段
static const int ENT_HEALTH = 0xE2; // short
static const int ENT_FLAGS  = 0x20; // dword，bit 0x01000000 = "在军械库范围内"

// 引擎每帧的军械库检查（0x004EA460 那个 mnu 回调）：
//     if (!player) return;
//     if (player->flags & 0x1000000) return;   // 在范围内 → 不关
//     if (FUN_00425830()) return;              // 联机
//     jmp 0x004DC280                           // 否则关闭 overlay
// 所以只要判断位为 1，菜单就会像原版站在军械库前一样稳住。
static const DWORD FLAG_AT_ARMORY = 0x01000000;

// 需要整段窃取的原始指令（6 字节，正好两条指令）
//   55        push ebp
//   8B EC     mov  ebp,esp
//   83 EC 58  sub  esp,0x58
static const unsigned char RENDER_PROLOG[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x58 };
static const DWORD RENDER_RESUME = 0x004B7116; // 窃取指令之后的位置

// ---------------------------------------------------------------------------
// 运行状态
// ---------------------------------------------------------------------------
static DWORD  g_base      = IMAGE_BASE;
static bool   g_enabled   = true;
static int    g_optKey    = 0;      // 0 = 跟随游戏内绑定
static int    g_optMod    = 0;      // 0 = 跟随游戏内绑定
static bool   g_logEnable = true;

static HMODULE g_self     = NULL;
static char    g_dir[MAX_PATH] = { 0 };

static void*  g_trampMem  = NULL;
volatile int  g_bypassBlock = 0;   // 1 = 放行一次关闭（热键主动关）

static void Log(const char* fmt, ...)
{
    if (!g_logEnable || !g_dir[0]) return;
    char path[MAX_PATH];
    sprintf(path, "%s\\BHD_LoadoutAnywhere.log", g_dir);
    FILE* f = fopen(path, "a");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fprintf(f, "\n");
    fclose(f);
}

static inline DWORD Ptr(DWORD va) { return g_base + (va - IMAGE_BASE); }

// ---------------------------------------------------------------------------
// 在目标 ±2GB 内分配可执行内存（E9 rel32 只能在 ±2GB 内跳）
// ---------------------------------------------------------------------------
static void* AllocNear(DWORD target, SIZE_T size)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    DWORD gran = si.dwAllocationGranularity;
    DWORD lo = (target > 0x20000000) ? (target - 0x1F000000) : gran;
    DWORD hi = target + 0x1F000000;
    if (hi < target) hi = 0x7FFF0000;

    for (DWORD addr = (target & ~(gran - 1)); addr > lo; addr -= gran) {
        void* p = VirtualAlloc((void*)addr, size, MEM_COMMIT | MEM_RESERVE,
                               PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    for (DWORD addr = (target & ~(gran - 1)) + gran; addr < hi; addr += gran) {
        void* p = VirtualAlloc((void*)addr, size, MEM_COMMIT | MEM_RESERVE,
                               PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// overlay 关闭探针（只做诊断 + 拦掉"同一次按键被引擎二次 toggle"）
//   返回 1 = 取消这次关闭
// ---------------------------------------------------------------------------
volatile DWORD g_openGuard = 0;    // 我们自己打开后的 400ms 窗口

static int __cdecl ProbeClose(DWORD caller)
{
    extern volatile int g_bypassBlock;

    if (g_bypassBlock) {
        Log("close-overlay from %08X (hotkey, allowed)", caller);
        return 0;
    }

    static DWORD s_last = 0;
    static int   s_n    = 0;
    if (caller != s_last) { s_last = caller; s_n = 0; }
    s_n++;
    if (s_n <= 3 || (s_n % 60) == 0) {
        Log("close-overlay from %08X (n=%d)", caller, s_n);
    }

    // 我们把 Armory 位打开后，同一次按键可能也会被引擎的动作分发器看到，
    // 于是它按"已开则关"再 toggle 一次 —— 这个必须拦。
    if (caller == 0x004615F6 || caller == 0x00461C59) {
        if ((int)(GetTickCount() - g_openGuard) < 0) {
            Log("  -> blocked (same-press toggle)");
            return 1;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// "假装站在军械库"：临时把 player->flags 的 0x1000000 位点亮
// ---------------------------------------------------------------------------
static DWORD s_patchedPlayer = 0;
static DWORD s_savedFlags    = 0;
static bool  s_patched       = false;

static void ArmoryBitOff(void)
{
    if (!s_patched) return;
    // 只有玩家指针没变才回写，避免实体已释放
    if (s_patchedPlayer && *(DWORD*)Ptr(VA_PLAYER) == s_patchedPlayer) {
        DWORD* f = (DWORD*)(s_patchedPlayer + ENT_FLAGS);
        DWORD v = *f;
        *f = (v & ~FLAG_AT_ARMORY) | (s_savedFlags & FLAG_AT_ARMORY);
        Log("armory bit OFF (flags %08X -> %08X)", v, *f);
    }
    s_patched = false;
    s_patchedPlayer = 0;
}

static void ArmoryBitOn(DWORD player)
{
    if (!player) return;
    if (s_patched && s_patchedPlayer == player) {
        *(DWORD*)(player + ENT_FLAGS) |= FLAG_AT_ARMORY;   // 每帧重申
        return;
    }
    ArmoryBitOff();
    DWORD v = *(DWORD*)(player + ENT_FLAGS);
    s_savedFlags    = v;
    s_patchedPlayer = player;
    s_patched       = true;
    *(DWORD*)(player + ENT_FLAGS) = v | FLAG_AT_ARMORY;
    Log("armory bit ON (flags %08X -> %08X)", v, *(DWORD*)(player + ENT_FLAGS));
}

// ---------------------------------------------------------------------------
// 每帧逻辑
// ---------------------------------------------------------------------------
typedef void (__cdecl *fn_entry)(int, int, int);
typedef void (__cdecl *fn_void)(void);

static void Tick(void)
{
    static int   s_prevDown = 0;
    static DWORD s_lastAct  = 0;
    static DWORD s_probeEnd = 0;   // 打开后的一小段观察窗口
    static int   s_probeN   = 0;

    if (!g_enabled) { s_prevDown = 0; ArmoryBitOff(); return; }

    // --- 逐帧维护 "假装在军械库" 位 ---
    if (s_patched) {
        DWORD p = *(DWORD*)Ptr(VA_PLAYER);
        if (*(int*)Ptr(VA_OVERLAY) != 0 && *(int*)Ptr(VA_FLAG) != 0 && p == s_patchedPlayer) {
            ArmoryBitOn(p);          // 引擎可能把它改掉，每帧重申
        } else {
            ArmoryBitOff();          // 菜单已关（应用/取消/ESC/我们的热键）
        }
    }

    // --- 观察窗口：记录打开后每几帧的 flag / overlay 状态 ---
    if (s_probeEnd) {
        DWORD t = GetTickCount();
        if ((int)(t - s_probeEnd) < 0) {
            if ((s_probeN++ % 3) == 0) {
                Log("probe f=%d flag=%d ovl=%d",
                    s_probeN, *(int*)Ptr(VA_FLAG), *(int*)Ptr(VA_OVERLAY));
            }
        } else {
            s_probeEnd = 0;
            Log("probe end flag=%d ovl=%d", *(int*)Ptr(VA_FLAG), *(int*)Ptr(VA_OVERLAY));
        }
    }

    DWORD player = *(DWORD*)Ptr(VA_PLAYER);
    if (!player) { s_prevDown = 0; ArmoryBitOff(); return; }

    BYTE* rec = (BYTE*)Ptr(VA_BIND);
    int rkey   = *(short*)(rec + REC_KEY);
    int rmouse = *(short*)(rec + REC_MOUSE);
    int rmod   = *(short*)(rec + REC_MOD);

    int key = (g_optKey != 0) ? g_optKey : rkey;
    int mod = (g_optMod != 0) ? g_optMod : rmod;

    static int s_lastKey = -1, s_lastMod = -1;
    if (key != s_lastKey || mod != s_lastMod) {
        s_lastKey = key; s_lastMod = mod;
        Log("hotkey resolved: key=0x%02X mod=0x%02X", key, mod);
    }

    // 鼠标键映射（滚轮不参与）
    int mouseVk = 0;
    if (key == 0) {
        switch (rmouse) {
        case 1:    mouseVk = VK_LBUTTON; break;
        case 2:    mouseVk = VK_RBUTTON; break;
        case 0x10: mouseVk = VK_MBUTTON; break;
        default:   mouseVk = 0;          break;
        }
    }
    if (key == 0 && mouseVk == 0) { s_prevDown = 0; return; }

    int down    = (key ? (GetAsyncKeyState(key) & 0x8000)
                       : (GetAsyncKeyState(mouseVk) & 0x8000)) ? 1 : 0;
    int modDown = (mod ? (GetAsyncKeyState(mod) & 0x8000) : 0x8000) ? 1 : 0;

    int now = (down && modDown) ? 1 : 0;
    int rising = (now && !s_prevDown);
    s_prevDown = now;
    if (!rising) return;

    DWORD nowMs = GetTickCount();
    if (nowMs - s_lastAct < 300) return; // 防连击

    // 死亡状态不弹菜单
    if (*(short*)(player + ENT_HEALTH) < 1) { s_prevDown = 1; return; }

    // 菜单已经开着 → 再按一次 = 主动关闭
    if (*(int*)Ptr(VA_OVERLAY) != 0) {
        s_lastAct = nowMs;
        g_bypassBlock = 1;
        ((fn_void)(void*)Ptr(VA_CLOSEOVL))();
        g_bypassBlock = 0;
        ArmoryBitOff();
        Log("close by hotkey (flag=%d, ovl=%d)", *(int*)Ptr(VA_FLAG),
            *(int*)Ptr(VA_OVERLAY));
        return;
    }

    // 走引擎自己的入口：SP → 装载 dfvovrly.mnu 并执行 0x4E9990；MP → 发换装请求
    s_lastAct = nowMs;
    ((fn_entry)(void*)Ptr(VA_ENTRY))(0, 0, 0);
    Log("open via %08X (player=%08X, flag=%d, ovl=%d)", VA_ENTRY, player,
        *(int*)Ptr(VA_FLAG), *(int*)Ptr(VA_OVERLAY));

    // 打开后立刻把"在军械库"位点上：引擎那个每帧回调（0x4EA460）就会放行，
    // 而不是把我们刚开出来的 overlay 关掉。
    ArmoryBitOn(player);
    g_openGuard = nowMs + 400;   // 这段窗口内拦掉引擎对同一次按键的二次 toggle

    s_probeEnd = nowMs + 1500;
    s_probeN   = 0;
}

static bool InstallCloseHook(void)
{
    BYTE* target = (BYTE*)Ptr(VA_CLOSEOVL);
    if (memcmp(target, CLOSE_PROLOG, 5) != 0) {
        Log("close-overlay prologue mismatch: %02X %02X %02X %02X %02X",
            target[0], target[1], target[2], target[3], target[4]);
        return false;
    }
    void* mem = AllocNear(VA_CLOSEOVL, 64);
    if (!mem) { Log("AllocNear(close) failed"); return false; }

    BYTE* p = (BYTE*)mem;
    int n = 0;
    memcpy(p + n, CLOSE_PROLOG, 5); n += 5;                     // push 0x647D44
    p[n++] = 0xFF; p[n++] = 0x74; p[n++] = 0x24; p[n++] = 0x04; // push [esp+4]  <- 调用者
    p[n++] = 0xE8;                                              // call ProbeClose
    {
        DWORD src = (DWORD)(void*)&ProbeClose;
        DWORD at  = (DWORD)(p + n);
        *(DWORD*)(p + n) = src - (at + 4);
    }
    n += 4;
    p[n++] = 0x83; p[n++] = 0xC4; p[n++] = 0x04;                // add esp,4
    p[n++] = 0x85; p[n++] = 0xC0;                               // test eax,eax
    p[n++] = 0x75; p[n++] = 0x05;                               // jne cancel
    p[n++] = 0xE9;                                              // jmp CLOSE_RESUME
    {
        DWORD at = (DWORD)(p + n);
        *(DWORD*)(p + n) = Ptr(CLOSE_RESUME) - (at + 4);
    }
    n += 4;
    p[n++] = 0x83; p[n++] = 0xC4; p[n++] = 0x04;                // cancel: add esp,4
    p[n++] = 0xC3;                                              // ret

    FlushInstructionCache(GetCurrentProcess(), p, n);

    BYTE patch[5];
    patch[0] = 0xE9;
    *(DWORD*)(patch + 1) = (DWORD)((BYTE*)mem - (target + 5));

    DWORD old;
    if (!VirtualProtect(target, 5, PAGE_EXECUTE_READWRITE, &old)) {
        Log("VirtualProtect(close) failed: %lu", GetLastError());
        return false;
    }
    memcpy(target, patch, 5);
    VirtualProtect(target, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, 5);
    Log("close-hook installed at %08X -> %p", VA_CLOSEOVL, mem);
    return true;
}

// ---------------------------------------------------------------------------
// 跳板：恢复被窃取的原指令 -> 调 Tick -> 跳回
// ---------------------------------------------------------------------------
static bool BuildTrampoline(void)
{
    void* mem = AllocNear(VA_RENDER, 64);
    if (!mem) { Log("AllocNear failed"); return false; }
    g_trampMem = mem;

    BYTE* p = (BYTE*)mem;
    int n = 0;
    memcpy(p + n, RENDER_PROLOG, 6); n += 6;              // 55 8B EC 83 EC 58

    p[n++] = 0xE8;                                        // call Tick
    {
        DWORD src = (DWORD)(void*)&Tick;
        DWORD at  = (DWORD)(p + n);
        *(DWORD*)(p + n) = src - (at + 4);
    }
    n += 4;

    p[n++] = 0xE9;                                        // jmp RENDER_RESUME
    {
        DWORD at = (DWORD)(p + n);
        *(DWORD*)(p + n) = Ptr(RENDER_RESUME) - (at + 4);
    }
    n += 4;

    FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}

static bool InstallHook(void)
{
    BYTE* target = (BYTE*)Ptr(VA_RENDER);
    if (memcmp(target, RENDER_PROLOG, 6) != 0) {
        Log("render prologue mismatch: %02X %02X %02X %02X %02X %02X",
            target[0], target[1], target[2], target[3], target[4], target[5]);
        return false;
    }
    if (!BuildTrampoline()) return false;

    BYTE patch[6];
    patch[0] = 0xE9;
    *(DWORD*)(patch + 1) = (DWORD)((BYTE*)g_trampMem - (target + 5));
    patch[5] = 0x90;

    DWORD old;
    if (!VirtualProtect(target, 6, PAGE_EXECUTE_READWRITE, &old)) {
        Log("VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    memcpy(target, patch, 6);
    VirtualProtect(target, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, 6);
    Log("hook installed at %08X -> %p", VA_RENDER, g_trampMem);
    return true;
}

// ---------------------------------------------------------------------------
// 配置
// ---------------------------------------------------------------------------
static int ReadNum(const char* sec, const char* key, int def, const char* file)
{
    char buf[64] = { 0 };
    GetPrivateProfileStringA(sec, key, "", buf, sizeof(buf), file);
    if (!buf[0]) return def;
    return (int)strtol(buf, NULL, 0); // 支持 10 / 0x10 两种写法
}

static void LoadConfig(void)
{
    char ini[MAX_PATH];
    sprintf(ini, "%s\\BHD_LoadoutAnywhere.ini", g_dir);

    g_enabled   = ReadNum("Loadout", "Enabled", 1, ini) != 0;
    g_optKey    = ReadNum("Loadout", "Key", 0, ini);   // 十进制或 0x 十六进制
    g_optMod    = ReadNum("Loadout", "Mod", 0, ini);
    g_logEnable = ReadNum("Loadout", "Log", 1, ini) != 0;

    Log("config: Enabled=%d Key=%d Mod=%d", g_enabled, g_optKey, g_optMod);
}

// ---------------------------------------------------------------------------
static DWORD WINAPI Boot(LPVOID)
{
    GetModuleFileNameA(g_self, g_dir, MAX_PATH);
    char* slash = strrchr(g_dir, '\\');
    if (slash) *slash = 0;

    LoadConfig();

    g_base = (DWORD)GetModuleHandleA(NULL);
    {
        char mod[MAX_PATH] = { 0 };
        GetModuleFileNameA(NULL, mod, MAX_PATH);
        Log("host module: %s base=%08X", mod, g_base);
    }
    if (g_base != IMAGE_BASE) {
        Log("WARNING: image base %08X != %08X", g_base, IMAGE_BASE);
    }

    Sleep(300); // 等主线程跑过初始化

    // 版本校验：统一入口 FUN_00425870 与 SP toggle FUN_0048B060
    const unsigned char sigEntry[12]  = { 0x55, 0x8B, 0xEC, 0xA1, 0x88, 0x21,
                                          0x9F, 0x00, 0x85, 0xC0, 0x74, 0x41 };
    const unsigned char sigToggle[38] = {
        0xA1, 0x90, 0xC2, 0x96, 0x00, 0x85, 0xC0, 0x74, 0x20,
        0xE8, 0x42, 0x12, 0x05, 0x00, 0x85, 0xC0, 0x74, 0x05,
        0xE9, 0x09, 0x12, 0x05, 0x00, 0x68, 0x90, 0x99, 0x4E,
        0x00, 0x68, 0x4C, 0xA8, 0x63, 0x00, 0xE8, 0x6A, 0x11,
        0x05, 0x00 };

    if (memcmp((void*)Ptr(VA_ENTRY), sigEntry, sizeof(sigEntry)) != 0) {
        BYTE* q = (BYTE*)Ptr(VA_ENTRY);
        Log("entry signature mismatch at %08X: %02X %02X %02X %02X %02X %02X",
            VA_ENTRY, q[0], q[1], q[2], q[3], q[4], q[5]);
        return 0;
    }
    if (memcmp((void*)Ptr(VA_TOGGLE), sigToggle, sizeof(sigToggle)) != 0) {
        BYTE* q = (BYTE*)Ptr(VA_TOGGLE);
        Log("toggle signature mismatch at %08X: %02X %02X %02X %02X %02X %02X",
            VA_TOGGLE, q[0], q[1], q[2], q[3], q[4], q[5]);
        return 0;
    }

    BYTE* rec = (BYTE*)Ptr(VA_BIND);
    Log("bind record: key=0x%04X mouse=0x%04X mod=0x%04X flags=0x%08X",
        *(short*)(rec + REC_KEY), *(short*)(rec + REC_MOUSE),
        *(short*)(rec + REC_MOD), *(DWORD*)(rec + REC_FLAGS));

    if (!g_enabled) { Log("disabled by ini"); return 0; }

    InstallHook();
    InstallCloseHook();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE h = CreateThread(NULL, 0, Boot, NULL, 0, NULL);
        if (h) CloseHandle(h);
    }
    return TRUE;
}
