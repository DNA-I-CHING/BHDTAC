# DFBHD 随时随地打开 Loadout 武器选单 —— 分析报告

目标：把"必须靠近军械库（Armory）按 Shift 才能打开选武器菜单"改成"游戏中任意位置随时打开"。

结论：**不需要改距离判定，也不需要拦关闭函数**。引擎每帧有一个"军械库范围内才保留 overlay"的检查，判断条件是 `player->flags & 0x01000000`。插件在菜单打开期间把这一位置 1，菜单即按原版语义保持显示；关闭时还原原值。

- 目标：`DFBHD.exe`（2,547,712 字节，ImageBase `0x00400000`，`DllCharacteristics=0`，无 ASLR）
- 依赖：无。纯运行时补丁，不改 exe，不改 `.mnu`，不改游戏目录任何文件。

---

## 1. 调用链（正向）

打开选单在原版走的是动作分发器，最终落到同一个"装载 overlay + 初始化"的组合：

```
按键(Shift) → 动作分发器 FUN_00460550
              case 0xD9 / case 0x1ED
                ├─ 检查 player->flags & 0x1000000  (0x004615CE / 0x00461C39)
                ├─ ovl != 0 → FUN_004DC280()  关闭（已开则关）
                └─ ovl == 0 → FUN_004DC1F0("dfvovrly.mnu", 0x004E9990)
                                 ├─ FUN_0056F8E0("dfvovrly.mnu")   装载界面
                                 ├─ FUN_0056F9C0("disable")
                                 ├─ 回调 0x004E9990
                                 │    ├─ [0x00AA82D8] = 1         loadout 界面激活
                                 │    ├─ 读 player+0x244 kit 索引
                                 │    └─ jmp 0x004E9340           重建候选列表
                                 ├─ FUN_005704B0("Startup",0)
                                 ├─ [0x00A35594] = 1              overlay 激活
                                 └─ ClipCursor
```

单机下 `FUN_00425870(0,0,0)` → `FUN_0048B060` 就是"进 overlay"这一支，等价于玩家在军械库按 Shift 的效果，可直接调用。`FUN_00425830()` 是联机判定，单机（`[0x009F2188]==0`）**恒返回 0**，与距离无关。

---

## 2. 关键代码段

### 2.1 真正的"军械库判断"（每帧回调，0x004EA460）

这是"跑远了菜单自动关闭"的唯一实现，也是界面弹出即消失的根因。

```
004EA460  A1 90 C2 96 00        mov  eax,[0x0096C290]          ; 当前玩家实体
004EA465  85 C0                 test eax,eax
004EA467  74 17                 je   0x4EA480                 ; 没有玩家 → 直接返回
004EA469  F7 40 20 00 00 00 01  test dword [eax+0x20],0x1000000
004EA470  75 0E                 jne  0x4EA480                 ; ★ 在军械库范围内 → 返回，不关
004EA472  E8 B9 B3 F3 FF        call 0x00425830                ; 联机判定（单机恒 0）
004EA477  85 C0                 test eax,eax
004EA479  75 05                 jne  0x4EA480
004EA47B  E9 00 1E FF FF        jmp  0x004DC280                ; 不满足 → 关闭 overlay
004EA480  C3                    ret
```

该函数作为 mnu 元素的每帧回调被调用：

```
00576EE4  FF D0                 call eax                       ; eax = [element+0xC0]
00576EE6  83 C4 18              add  esp,0x18                  ; ← 关闭后的返回地址
```

所以运行时打到 `0x004DC280` 的"关闭"返回地址是 `0x00576EE6`，一帧 3 次——它就是在等"你还在不在军械库"。

### 2.2 动作分发器里的同一个位（0x00460550）

```
004615C6  3B C3                 cmp  eax,ebx
004615C8  0F 84 A4 06 00 00     je   0x461C72                 ; 玩家为空
004615CE  F7 40 20 00 00 00 01  test dword [eax+0x20],0x1000000
004615D5  75 0D                 jne  0x4615E4                 ; 在军械库 → 允许
004615D7  E8 54 42 FC FF        call 0x00425830                ; 联机
004615DC  85 C0                 test eax,eax
004615DE  0F 84 8E 06 00 00     je   0x461C72                 ; 都不满足 → 什么都不做
004615E4  E8 C7 AC 07 00        call 0x004DC2B0                ; return ovl
004615E9  85 C0                 test eax,eax
004615EB  0F 84 6F 06 00 00     je   0x461C60                 ; 没开 → 去开
004615F1  E8 8A AC 07 00        call 0x004DC280                ; 已开 → 关
```

`0x00461C39` 起是另一处完全同构的 `case`。这两处就是"同一次按键被引擎二次 toggle"的来源。

### 2.3 overlay 的开/关

```
004DC1F0  清 4 个 UI 全局 → FUN_0056F580 / FUN_0056F8E0(菜单名)
          → FUN_0056F9C0("disable") → call 回调(0x004E9990)
          → FUN_005704B0("Startup",0) → [0x00A35594]=1 → ClipCursor

004DC280  68 44 7D 64 00        push 0x00647D44                ; "Startup"
004DC285  E8 ...                call FUN_00570720
          C7 05 94 55 A3 00 00 00 00 00   mov [0x00A35594],0    ; overlay 关闭
          E8 ...                call FUN_0056F650
          E9 ...                jmp  FUN_004628B0
```

`FUN_004DC2B0()` 就是 `return [0x00A35594]`。渲染侧（`FUN_004B7110` 内 `0x004B79D4`）只有在 `ovl != 0 && [0x00AA82D8] != 0` 时才画 loadout 窗口框，所以 `ovl` 掉 0 就等于界面消失。

---

## 3. 两条失败的思路（记录用）

| 做法 | 结果 | 原因 |
| --- | --- | --- |
| 直接 `call 0x004E9990` | 无效 | 它只是 overlay 装载完成后的初始化回调，跳过 `dfvovrly.mnu` 装载就不会有界面。另：入口是 `0x004E9990`，早前误写成 `0x004E998F`（差 1 字节，签名必失败） |
| 在 `0x004DC280` 上压制"每帧关闭" | 能撑住但按下一次的时机很脆 | 阈值策略慢，且把关闭拦掉只是让标志留着，mnu 侧并不是正常打开状态 |

---

## 4. 打补丁方案（v5）

三件事：一个渲染钩子取帧、一个关闭钩子做诊断、一个实体标志位的临时点亮。

### 4.1 渲染钩子：拿每帧

```
目标  0x004B7110   55 8B EC 83 EC 58      push ebp / mov ebp,esp / sub esp,0x58
补丁  0x004B7110   E9 <rel32> 90           jmp trampoline（+1 字节 NOP 补齐 6 字节）
恢复  0x004B7116

跳板（VirtualAlloc RWX，必须分配在目标 ±2GB 内，E9 rel32 才够得着）
    55 8B EC 83 EC 58        ; 原始 6 字节
    E8 <rel32>               ; call Tick
    E9 <rel32>               ; jmp 0x004B7116
```

### 4.2 关闭钩子：只做诊断（可选）

```
目标  0x004DC280   68 44 7D 64 00          push 0x00647D44（整条 5 字节，长度刚好）
补丁  0x004DC280   E9 <rel32>              jmp trampoline
恢复  0x004DC285

跳板
    68 44 7D 64 00           ; 恢复 push "Startup"
    FF 74 24 04              ; push [esp+4]   ← 调用者返回地址
    E8 <rel32>               ; call ProbeClose(caller) -> eax: 1=取消关闭
    83 C4 04                 ; add esp,4
    85 C0                    ; test eax,eax
    75 05                    ; jne cancel
    E9 <rel32>               ; jmp 0x004DC285   正常关闭
cancel:
    83 C4 04                 ; add esp,4
    C3                       ; ret              取消关闭
```

`ProbeClose` 只做两件事：按调用者写日志；在我们自己打开后的 400ms 内，拦掉 `0x004615F6` / `0x00461C59`（动作分发器的"已开则关"），防止同一次按键被引擎二次 toggle。

### 4.3 核心：临时把玩家标成"在军械库"

```c
// VA_PLAYER = 0x0096C290（当前玩家实体），字段 +0x20 = flags
#define ENT_FLAGS       0x20
#define FLAG_AT_ARMORY  0x01000000

static DWORD s_player, s_saved;
static bool  s_patched;

static void ArmoryBitOn(DWORD player)
{
    if (!player) return;
    if (s_patched && s_player == player) {
        *(DWORD*)(player + ENT_FLAGS) |= FLAG_AT_ARMORY;   // 每帧重申
        return;
    }
    ArmoryBitOff();
    DWORD v = *(DWORD*)(player + ENT_FLAGS);
    s_saved = v; s_player = player; s_patched = true;
    *(DWORD*)(player + ENT_FLAGS) = v | FLAG_AT_ARMORY;
}

static void ArmoryBitOff(void)
{
    if (!s_patched) return;
    if (s_player && *(DWORD*)VA_PLAYER == s_player) {      // 指针没变才回写
        DWORD* f = (DWORD*)(s_player + ENT_FLAGS);
        *f = (*f & ~FLAG_AT_ARMORY) | (s_saved & FLAG_AT_ARMORY);
    }
    s_patched = false; s_player = 0;
}
```

打开与关闭：

```c
// 打开：走引擎自己的单机入口
((void(__cdecl*)(int,int,int))VA_ENTRY)(0, 0, 0);   // FUN_00425870 → SP: FUN_0048B060
ArmoryBitOn(player);                                // 立刻点亮，赶在 mnu 每帧检查之前
g_openGuard = GetTickCount() + 400;                 // 同按二次 toggle 的保护窗

// 关闭：直接调 close-overlay，绕过自己的压制
g_bypassBlock = 1;
((void(__cdecl*)(void))VA_CLOSEOVL)();
g_bypassBlock = 0;
ArmoryBitOff();                                     // 还原原值
```

每帧维护：

```c
if (s_patched) {
    if (*(int*)VA_OVERLAY != 0 && *(int*)VA_FLAG != 0 && *(DWORD*)VA_PLAYER == s_player)
        ArmoryBitOn(*(DWORD*)VA_PLAYER);    // 重申，防引擎改回去
    else
        ArmoryBitOff();                     // 应用/取消/ESC/热键 → 还原
}
```

### 4.4 触发

- 键位跟随游戏内绑定：绑定记录 `0x0062D0B4`，`+0x04` 修饰标志、`+0x10` 主键 VK、`+0x12` 鼠标键、`+0x16` 组合前缀。实机解析结果为 `key=0x10 (VK_SHIFT) / mod=0`。
- 上升沿 + 300ms 冷却 + 玩家非空 + 生命 `[player+0xE2] >= 1`。
- 菜单开着时再按一次 = 主动关闭（引擎语义：再按即关，没有额外配置项）。

### 4.5 签名校验（版本迁移用）

```
0x00425870 : 55 8B EC A1 88 21 9F 00 85 C0 74 41                    (12)
0x0048B060 : A1 90 C2 96 00 85 C0 74 20 E8 42 12 05 00 85 C0 74 05
             E9 09 12 05 00 68 90 99 4E 00 68 4C A8 63 00 E8 6A 11
             05 00                                                   (38)
0x004DC280 : 68 44 7D 64 00                                         (5)
0x004B7110 : 55 8B EC 83 EC 58                                       (6)
```

任一处不匹配就放弃安装并写日志，不会半途打脏补丁。

---

## 5. 验证（日志）

v4 是"打开即被关"，v5 是"打开后稳住"：

```
[17:16:22] open via 00425870 (player=0E5254A0, flag=1, ovl=1)
[17:16:22] close-overlay from 00576EE6 (n=1)     ← 每个 mnu 帧回调都在请求关闭
[17:16:22] close-overlay from 00576EE6 (n=60)
```

```
[17:19:5x] open via 00425870 (player=..., flag=1, ovl=1)
[17:19:5x] armory bit ON (flags 00000000 -> 01000000)
[17:19:5x] probe f=1 flag=1 ovl=1                ← 不再被关，界面维持
[17:19:5x] close-overlay from 004EA194 (n=1)      ← 应用/取消后才关
[17:19:5x] armory bit OFF (flags 01000000 -> 00000000)
```

`0x00576EE6` 不再出现，说明 `0x004EA460` 那条每帧检查已经放行。

---

## 6. 已知边界

- 联机：`FUN_00425870` 在联机走网络命令 `0x16`，中途换装的服务端语义未验证。
- 载具内、过场、暂停界面下触发未逐一验证。
- 点亮 `0x1000000` 期间引擎会认为玩家在军械库范围内，相关 HUD 提示逻辑可能短暂出现；菜单关闭即还原原值。
- 玩家指针在还原前变化时放弃回写（宁可留一位也不写到野指针）。

---

## 7. 交付物

| 文件 | 说明 |
| --- | --- |
| `BHD_LoadoutAnywhere.cpp` | 源码（v5） |
| `BHD_LoadoutAnywhere.asi` | 编译产物（x86 DLL，任改后缀） |
| `BHD_LoadoutAnywhere.ini` | `[Loadout] Enabled / Key / Mod / Log` |
| `改动说明.md` | 逐版迭代记录 |
| `分析报告_CN.md` / `Analysis_EN.md` | 本报告 |

编译：

```
cl /nologo /LD /O2 /MT /EHsc /utf-8 /D_CRT_SECURE_NO_WARNINGS ^
   BHD_LoadoutAnywhere.cpp /Fe:BHD_LoadoutAnywhere.asi
```
