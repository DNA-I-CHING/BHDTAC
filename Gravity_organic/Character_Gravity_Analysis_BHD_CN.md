# Delta Force: Black Hawk Down — 人物重力分析

> **目标程序**：`DFBHD.exe`（PE32 / x86 / ImageBase `0x00400000`）
> **分析方法**：Ghidra 静态反编译 + capstone 字节校验 + Unicorn 指令级沙盒
> **文档类型**：逆向笔记 / MOD 参考
> **声明**：仅供学习、研究与单人 MOD 使用。请支持正版，勿用于联机作弊或商业用途。

---

## 目录

- [1. 摘要](#1-摘要)
- [2. 目标与环境](#2-目标与环境)
- [3. 类表与实体字段](#3-类表与实体字段)
- [4. 玩家/人类重力（upfx）](#4-玩家人类重力upfx)
- [5. AI 重力（org2）](#5-ai-重力org2)
- [6. 地面碰撞与坠落伤害](#6-地面碰撞与坠落伤害)
- [7. Unicorn 验证](#7-unicorn-验证)
- [8. 补丁](#8-补丁)
- [9. 附录：地址速查](#9-附录地址速查)

---

## 1. 摘要

BHD 的人物重力是引擎自己的 **16.16 定点逐帧运动学积分**，没有 Havok / ODE 之类的第三方刚体物理。人物分两套更新类：

| 对象 | 类名 | 更新函数 | 重力指令 | 常量 |
|---|---|---|---|---|
| 玩家/人类 | `upfx` | `0x0047CA90` | `0x0047EBB3 add dword [ebx+0x74], -0xD0` | `-0xD0 = -208` |
| AI 有机体 | `org2` | `0x00477350` | `0x0047C488 add dword [esi+0x74], -0xD00` | `-0xD00 = -3328` |

关键字段：

- `entity + 0x08 / 0x0C / 0x10`：X / Y / **Z** 位置（16.16）
- `entity + 0x6C / 0x70 / 0x74`：Vx / Vy / **Vz**（16.16）
- `entity + 0x20`：状态标志

两个核心步骤：

```c
if ((flags & 0x420000) == 0)
    Vz += GRAVITY;      // 玩家 -0xD0 / AI -0xD00
Z += Vz;                // 位置积分
```

---

## 2. 目标与环境

| 项 | 值 |
|---|---|
| 文件 | `DFBHD.exe` |
| 格式 | PE32（32 位 x86） |
| ImageBase | `0x00400000` |
| MD5 | `d6f51ad03ca62f040586b8b5e3ca8181` |
| 入口点 | `0x005C4F8B` |
| 代码段 | `.text`，VA `0x00401000`，文件偏移 `0x1000`，大小 `0x1E4000` |
| VA → 文件偏移 | `file_off = VA - 0x400000`（本版本 `.text` 的 RVA 与文件偏移一致） |

---

## 3. 类表与实体字段

### 3.1 行为类表

`0x0063BE60` 起是 16 字节一组的类表：

```
[函数指针 4 字节][0 4 字节][类名 4 字节][0 4 字节]
```

实测条目：

| 表项地址 | 类名 | 函数指针 |
|---|---|---|
| `0x0063BED0` | `org0` | `0x0046CC40` |
| `0x0063BEE0` | `org1` | `0x00477310` |
| `0x0063BEF0` | `org2` | `0x00477350` |
| `0x0063BF00` | `upfx` | `0x0047CA90` |

本地玩家指针 `DAT_0096c290` 在 `FUN_00480EB0`（`plyr` 类初始化）中赋值：

```c
if (DAT_009f2188 == 0)
    DAT_0096c290 = param_1;
```

`0x0047CA90` 内部多处 `if (entity == DAT_0096c290)` 做玩家特判，因此 `upfx / 0x47CA90` 是玩家/人类角色的主更新。

### 3.2 实体字段

| 偏移 | 含义 |
|---|---|
| `+0x08 / +0x0C / +0x10` | 世界坐标 X / Y / Z（16.16） |
| `+0x6C / +0x70 / +0x74` | 速度 Vx / Vy / Vz（16.16，单位/帧） |
| `+0x20` | 状态标志 |
| `+0xE2` | 生命值（short） |
| `+0x224` | 实体更新函数指针 |

---

## 4. 玩家/人类重力（upfx）

函数：`0x0047CA90`（Ghidra 中已重命名为 `人物重力与移动更新_upfx`）。

### 4.1 指令

```asm
0047EBAB  f7 c1 00 00 42 00        test ecx, 0x420000        ; ecx = [entity+0x20]
0047EBB1  75 07                    jne  0047EBBA             ; 攀爬/特殊状态跳过重力
0047EBB3  81 43 74 30 FF FF FF     add  dword ptr [ebx+0x74], -0xD0
0047EBBA  b9 00 C0 FF FF           mov  ecx, -0x4000
0047EBBF  39 4B 74                 cmp  dword ptr [ebx+0x74], ecx
0047EBC2  7D 03                    jge  0047EBC7
0047EBC4  89 4B 74                 mov  dword ptr [ebx+0x74], ecx   ; 终端速度
```

### 4.2 位置积分

```asm
0047EC18  8B 53 74                 mov  edx, dword ptr [ebx+0x74]   ; Vz
0047EC1B  03 D0                    add  edx, eax                    ; + 平台竖直增量
0047EC1D  8B 43 10                 mov  eax, dword ptr [ebx+0x10]   ; Z
0047EC20  03 C2                    add  eax, edx
0047EC25  89 43 10                 mov  dword ptr [ebx+0x10], eax   ; Z += Vz
```

等价伪代码：

```c
uint flags = *(uint *)(entity + 0x20);

if ((flags & 0x420000) == 0)
    *(int *)(entity + 0x74) += -0xD0;

if (*(int *)(entity + 0x74) < -0x4000)
    *(int *)(entity + 0x74) = -0x4000;

*(int *)(entity + 0x08) += *(int *)(entity + 0x6C) + platform_dx;
*(int *)(entity + 0x0C) += *(int *)(entity + 0x70) + platform_dy;
*(int *)(entity + 0x10) += *(int *)(entity + 0x74) + platform_dz;
```

### 4.3 门控

`(flags & 0x420000) != 0` 时跳过重力：

- `0x00400000`：攀爬/梯子状态（该函数在置位且 bit2 为 0 时会把 Vz 清零）
- `0x00020000`：另一类特殊状态

### 4.4 玩家特判

在积分分支里，本地玩家（`entity == DAT_0096c290`）的水平位移会使用 `lea ecx, [ecx + esi*2]` 的形式，即平台水平增量按 2 倍计入；普通实体为 1 倍。重力本身不变。

---

## 5. AI 重力（org2）

函数：`0x00477350`（Ghidra 中已重命名为 `AI人物重力与移动更新_org2`）。

```asm
0047C47F  f7 46 20 00 00 42 00     test dword ptr [esi+0x20], 0x420000
0047C486  75 07                    jne  0047C48F
0047C488  81 46 74 00 F3 FF FF     add  dword ptr [esi+0x74], -0xD00
0047C48F  8B 4E 74                 mov  ecx, dword ptr [esi+0x74]
0047C492  B8 00 00 FF FF           mov  eax, -0x10000
0047C497  3B C8                    cmp  ecx, eax
0047C499  7D 03                    jge  0047C49E
0047C49B  89 46 74                 mov  dword ptr [esi+0x74], eax   ; 终端速度
```

- 门控与玩家相同：`flags & 0x420000`
- 重力：`-0xD00 = -3328`（16.16 下约 `-0.050781` 单位/帧²）
- 终端速度：`-0x10000`
- `org1`（`0x00477310`，已重命名为 `AI人物更新入口_org1`）直接调用 `0x00477350`

---

## 6. 地面碰撞与坠落伤害

重力积分后调用 `0x00473600`（`角色移动与梯子吸附`），返回值是地面穿透量。

```c
int penetration = 角色移动与梯子吸附(entity, dz_local, ?);

if (penetration < 1) {
    *(int *)(entity + 0x10) -= penetration;   // 顶出地面

    if (*(int *)(entity + 0x74) < -0x37FF && FUN_004072d0() == 0) {
        short hp = *(short *)(entity + 0xE2);
        int dmg = (-0x3800 - *(int *)(entity + 0x74)) >> 4;
        if (hp < dmg)
            dmg = hp;
        *(short *)(entity + 0xE2) = hp - dmg;
    }
    *(int *)(entity + 0x74) = 0;              // 触地清零 Vz
}
```

- 坠落伤害阈值：`Vz < -0x37FF`（约 `-0.2187` 单位/帧）
- 伤害公式：`(-0x3800 - Vz) >> 4`
- 触地后 `Vz = 0`

---

## 7. Unicorn 验证

用 Unicorn 直接执行 `0x0047EBAB`–`0x0047EC25` 的真实指令字节，实体初始 `Z = 3.0`、`Vx = 0x100`、`Vy = 0x200`：

| 场景 | Vz | Z |
|---|---|---|
| 正常，`flags = 0` | `0 → -208`（`-0.003174`） | `3.0000 → 2.9968` |
| `flags = 0x20000` | `0` | `3.0000` 不变 |
| `flags = 0x400000` | `0` | `3.0000` 不变 |
| `Vz = -0x5000` | 钳制到 `-0x4000` | `3.0000 → 2.7500` |

水平积分同时验证：X `1.0 → 1.0039`，Y `2.0 → 2.0078`，与 `Vx/Vy` 一致。

---

## 8. 补丁

脚本：`patch_bhd_gravity.py`（仅用 Python 标准库，无第三方依赖）。

```bash
# 同目录
python patch_bhd_gravity.py DFBHD.exe

# 其他目录
python patch_bhd_gravity.py "D:\你的目录\DFBHD.exe"

# 不带参数：自动在当前目录/脚本目录查找
python patch_bhd_gravity.py

# 直接指定对象和自定义值（跳过交互）
python patch_bhd_gravity.py DFBHD.exe --target player --value -0.001
python patch_bhd_gravity.py DFBHD.exe --target ai --value 0.002
python patch_bhd_gravity.py DFBHD.exe --target both --value 0
```

交互模式会先显示原值参考：

```
参考：原游戏重力值（16.16 定点，单位/帧²）
  玩家/人类 (upfx): -0xd0 (-208) ≈ -0.003174
  AI (org2)       : -0xd00 (-3328) ≈ -0.050781
```

然后输入新值；输入原值即可恢复默认手感。

### 8.1 补丁点

| 目标 | VA | 文件偏移 | 原始字节 | imm32 偏移 |
|---|---|---|---|---|
| 玩家 `upfx` | `0x0047EBB3` | `0x7EBB3` | `81 43 74 30 FF FF FF` | `0x7EBB6` |
| AI `org2` | `0x0047C488` | `0x7C488` | `81 46 74 00 F3 FF FF` | `0x7C48B` |

两处都是 7 字节 `81 <modrm> 74 <imm32>`，只改 imm32。脚本先按 VA 校验；版本偏移不同时，用 11/12 字节上下文签名在可执行段中唯一定位，命中多处直接中止。

### 8.2 输出

- 输出到**源 exe 所在目录**：`DFBHD_patched_<player|ai|both>_g<数值>.exe`
- 不覆盖原 `DFBHD.exe`
- 无 `dist` 目录

---

## 9. 附录：地址速查

| 地址 | 说明 | Ghidra 名称 |
|---|---|---|
| `0x0047CA90` | 玩家/人类更新（含重力） | `人物重力与移动更新_upfx` |
| `0x0047EBB3` | 玩家重力 `-0xD0` | — |
| `0x0047EBAB` | 玩家重力门控 `flags & 0x420000` | — |
| `0x0047EBBA` | 玩家终端速度 `-0x4000` | — |
| `0x0047EC25` | 玩家 `Z += Vz` 写回 | — |
| `0x0047EC33` | 调用 `角色移动与梯子吸附` | — |
| `0x00477350` | AI 有机体更新（含重力） | `AI人物重力与移动更新_org2` |
| `0x0047C488` | AI 重力 `-0xD00` | — |
| `0x0047C492` | AI 终端速度 `-0x10000` | — |
| `0x00477310` | `org1` 更新入口 | `AI人物更新入口_org1` |
| `0x00473600` | 角色移动与梯子吸附 | `角色移动与梯子吸附` |
| `0x00480EB0` | 玩家初始化（写入 `DAT_0096c290`） | `玩家初始化_plyr` |
| `0x00416880` | 按更新函数做实体注册 | `角色实体注册_按更新函数` |
| `0x00459760` | 水体感知的实体重力（`-0x14E`） | `水体实体重力积分` |
| `0x00459470` | 通用实体重力（`-0x14E`） | `通用实体重力积分` |
| `0x0063BED0` | 行为类表 `org0/org1/org2/upfx` | — |
