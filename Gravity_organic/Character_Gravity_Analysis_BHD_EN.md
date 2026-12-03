# Delta Force: Black Hawk Down — Character Gravity Analysis

> **Target**: `DFBHD.exe` (PE32 / x86 / ImageBase `0x00400000`)
> **Method**: Ghidra static decompilation + capstone byte verification + Unicorn instruction-level sandbox
> **Document type**: Reverse-engineering notes / modding reference
> **Disclaimer**: For learning, research, and single-player modding only. Support the official release. Do not use for online cheating or commercial purposes.

---

## Table of Contents

- [1. Summary](#1-summary)
- [2. Target and Environment](#2-target-and-environment)
- [3. Class Table and Entity Layout](#3-class-table-and-entity-layout)
- [4. Player/Human Gravity (upfx)](#4-playerhuman-gravity-upfx)
- [5. AI Gravity (org2)](#5-ai-gravity-org2)
- [6. Ground Collision and Fall Damage](#6-ground-collision-and-fall-damage)
- [7. Unicorn Verification](#7-unicorn-verification)
- [8. Patch](#8-patch)
- [9. Appendix: Address Cheat Sheet](#9-appendix-address-cheat-sheet)

---

## 1. Summary

Character gravity in BHD is an in-house **16.16 fixed-point, per-tick kinematic integrator**; there is no Havok/ODE-style rigid-body engine. Characters use two update classes:

| Subject | Class | Update function | Gravity instruction | Constant |
|---|---|---|---|---|
| Player / human | `upfx` | `0x0047CA90` | `0x0047EBB3 add dword [ebx+0x74], -0xD0` | `-0xD0 = -208` |
| AI organic | `org2` | `0x00477350` | `0x0047C488 add dword [esi+0x74], -0xD00` | `-0xD00 = -3328` |

Key fields:

- `entity + 0x08 / 0x0C / 0x10`: X / Y / **Z** position (16.16)
- `entity + 0x6C / 0x70 / 0x74`: Vx / Vy / **Vz** (16.16)
- `entity + 0x20`: state flags

The two core steps each tick:

```c
if ((flags & 0x420000) == 0)
    Vz += GRAVITY;      // player -0xD0 / AI -0xD00
Z += Vz;                // position integration
```

---

## 2. Target and Environment

| Item | Value |
|---|---|
| File | `DFBHD.exe` |
| Format | PE32 (32-bit x86) |
| ImageBase | `0x00400000` |
| MD5 | `d6f51ad03ca62f040586b8b5e3ca8181` |
| Entry point | `0x005C4F8B` |
| Code section | `.text`, VA `0x00401000`, file offset `0x1000`, size `0x1E4000` |
| VA → file offset | `file_off = VA - 0x400000` (for this build, `.text` RVA equals file offset) |

---

## 3. Class Table and Entity Layout

### 3.1 Behavior class table

Starting at `0x0063BE60`, entries are 16 bytes each:

```
[function pointer (4)][0 (4)][class name (4)][0 (4)]
```

Observed entries:

| Entry address | Class | Function pointer |
|---|---|---|
| `0x0063BED0` | `org0` | `0x0046CC40` |
| `0x0063BEE0` | `org1` | `0x00477310` |
| `0x0063BEF0` | `org2` | `0x00477350` |
| `0x0063BF00` | `upfx` | `0x0047CA90` |

The local-player pointer `DAT_0096c290` is assigned in `FUN_00480EB0` (the `plyr` class initializer):

```c
if (DAT_009f2188 == 0)
    DAT_0096c290 = param_1;
```

`0x0047CA90` contains multiple `if (entity == DAT_0096c290)` checks, so `upfx / 0x47CA90` is the player/human update.

### 3.2 Entity layout

| Offset | Meaning |
|---|---|
| `+0x08 / +0x0C / +0x10` | World position X / Y / Z (16.16) |
| `+0x6C / +0x70 / +0x74` | Velocity Vx / Vy / Vz (16.16, units/tick) |
| `+0x20` | State flags |
| `+0xE2` | Health (short) |
| `+0x224` | Entity update function pointer |

---

## 4. Player/Human Gravity (upfx)

Function: `0x0047CA90` (renamed in Ghidra to `人物重力与移动更新_upfx`).

### 4.1 Instructions

```asm
0047EBAB  f7 c1 00 00 42 00        test ecx, 0x420000        ; ecx = [entity+0x20]
0047EBB1  75 07                    jne  0047EBBA             ; skip while climbing/special
0047EBB3  81 43 74 30 FF FF FF     add  dword ptr [ebx+0x74], -0xD0
0047EBBA  b9 00 C0 FF FF           mov  ecx, -0x4000
0047EBBF  39 4B 74                 cmp  dword ptr [ebx+0x74], ecx
0047EBC2  7D 03                    jge  0047EBC7
0047EBC4  89 4B 74                 mov  dword ptr [ebx+0x74], ecx   ; terminal velocity
```

### 4.2 Position integration

```asm
0047EC18  8B 53 74                 mov  edx, dword ptr [ebx+0x74]   ; Vz
0047EC1B  03 D0                    add  edx, eax                    ; + platform dz
0047EC1D  8B 43 10                 mov  eax, dword ptr [ebx+0x10]   ; Z
0047EC20  03 C2                    add  eax, edx
0047EC25  89 43 10                 mov  dword ptr [ebx+0x10], eax   ; Z += Vz
```

Equivalent pseudocode:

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

### 4.3 Gate

Gravity is skipped when `(flags & 0x420000) != 0`:

- `0x00400000`: climbing/ladder state (the function also zeroes Vz when this bit is set and bit 2 is clear)
- `0x00020000`: another special state

### 4.4 Player special case

In the integration branch, the local player (`entity == DAT_0096c290`) uses `lea ecx, [ecx + esi*2]`, i.e. the horizontal platform delta is applied at 2x; other entities use 1x. Gravity itself is unchanged.

---

## 5. AI Gravity (org2)

Function: `0x00477350` (renamed in Ghidra to `AI人物重力与移动更新_org2`).

```asm
0047C47F  f7 46 20 00 00 42 00     test dword ptr [esi+0x20], 0x420000
0047C486  75 07                    jne  0047C48F
0047C488  81 46 74 00 F3 FF FF     add  dword ptr [esi+0x74], -0xD00
0047C48F  8B 4E 74                 mov  ecx, dword ptr [esi+0x74]
0047C492  B8 00 00 FF FF           mov  eax, -0x10000
0047C497  3B C8                    cmp  ecx, eax
0047C499  7D 03                    jge  0047C49E
0047C49B  89 46 74                 mov  dword ptr [esi+0x74], eax   ; terminal velocity
```

- Same gate: `flags & 0x420000`
- Gravity: `-0xD00 = -3328` (about `-0.050781` units/tick² in 16.16)
- Terminal velocity: `-0x10000`
- `org1` (`0x00477310`, renamed `AI人物更新入口_org1`) calls `0x00477350` directly

---

## 6. Ground Collision and Fall Damage

After integration, the function calls `0x00473600` (`角色移动与梯子吸附`, "character movement and ladder attachment"), which returns the ground penetration.

```c
int penetration = 角色移动与梯子吸附(entity, dz_local, ?);

if (penetration < 1) {
    *(int *)(entity + 0x10) -= penetration;   // push out of the ground

    if (*(int *)(entity + 0x74) < -0x37FF && FUN_004072d0() == 0) {
        short hp = *(short *)(entity + 0xE2);
        int dmg = (-0x3800 - *(int *)(entity + 0x74)) >> 4;
        if (hp < dmg)
            dmg = hp;
        *(short *)(entity + 0xE2) = hp - dmg;
    }
    *(int *)(entity + 0x74) = 0;              // zero Vz on contact
}
```

- Fall-damage threshold: `Vz < -0x37FF` (about `-0.2187` units/tick)
- Damage: `(-0x3800 - Vz) >> 4`
- `Vz = 0` after ground contact

---

## 7. Unicorn Verification

Unicorn executed the real instruction bytes `0x0047EBAB`–`0x0047EC25` with initial `Z = 3.0`, `Vx = 0x100`, `Vy = 0x200`:

| Scenario | Vz | Z |
|---|---|---|
| Normal, `flags = 0` | `0 → -208` (`-0.003174`) | `3.0000 → 2.9968` |
| `flags = 0x20000` | `0` | `3.0000` unchanged |
| `flags = 0x400000` | `0` | `3.0000` unchanged |
| `Vz = -0x5000` | clamped to `-0x4000` | `3.0000 → 2.7500` |

Horizontal integration was verified too: X `1.0 → 1.0039`, Y `2.0 → 2.0078`, matching `Vx/Vy`.

---

## 8. Patch

Script: `patch_bhd_gravity.py` (Python standard library only).

```bash
# Same directory
python patch_bhd_gravity.py DFBHD.exe

# Another directory
python patch_bhd_gravity.py "D:\your\dir\DFBHD.exe"

# No arguments: auto-detect in the current/script directory
python patch_bhd_gravity.py

# Specify target and a custom value (skip the prompts)
python patch_bhd_gravity.py DFBHD.exe --target player --value -0.001
python patch_bhd_gravity.py DFBHD.exe --target ai --value 0.002
python patch_bhd_gravity.py DFBHD.exe --target both --value 0
```

Interactive mode shows the original values first:

```
参考：原游戏重力值（16.16 定点，单位/帧²）
  玩家/人类 (upfx): -0xd0 (-208) ≈ -0.003174
  AI (org2)       : -0xd00 (-3328) ≈ -0.050781
```

Then it asks for a new value. Entering the original value restores the default feel.

### 8.1 Patch sites

| Target | VA | File offset | Original bytes | imm32 offset |
|---|---|---|---|---|
| Player `upfx` | `0x0047EBB3` | `0x7EBB3` | `81 43 74 30 FF FF FF` | `0x7EBB6` |
| AI `org2` | `0x0047C488` | `0x7C488` | `81 46 74 00 F3 FF FF` | `0x7C48B` |

Both are 7-byte `81 <modrm> 74 <imm32>` instructions; only imm32 is changed. The script validates the VA first; if the version offset differs, it locates the unique 11/12-byte context signature in executable sections and aborts on multiple hits.

### 8.2 Output

- Written **next to the source exe**: `DFBHD_patched_<player|ai|both>_g<value>.exe`
- The original `DFBHD.exe` is never overwritten
- No `dist` directory

---

## 9. Appendix: Address Cheat Sheet

| Address | Meaning | Ghidra name |
|---|---|---|
| `0x0047CA90` | Player/human update (with gravity) | `人物重力与移动更新_upfx` |
| `0x0047EBB3` | Player gravity `-0xD0` | — |
| `0x0047EBAB` | Player gravity gate `flags & 0x420000` | — |
| `0x0047EBBA` | Player terminal velocity `-0x4000` | — |
| `0x0047EC25` | Player `Z += Vz` store | — |
| `0x0047EC33` | Call to `角色移动与梯子吸附` | — |
| `0x00477350` | AI organic update (with gravity) | `AI人物重力与移动更新_org2` |
| `0x0047C488` | AI gravity `-0xD00` | — |
| `0x0047C492` | AI terminal velocity `-0x10000` | — |
| `0x00477310` | `org1` update entry | `AI人物更新入口_org1` |
| `0x00473600` | Character movement and ladder attachment | `角色移动与梯子吸附` |
| `0x00480EB0` | Player init (writes `DAT_0096c290`) | `玩家初始化_plyr` |
| `0x00416880` | Entity registration by update function | `角色实体注册_按更新函数` |
| `0x00459760` | Water-aware entity gravity (`-0x14E`) | `水体实体重力积分` |
| `0x00459470` | Generic entity gravity (`-0x14E`) | `通用实体重力积分` |
| `0x0063BED0` | Behavior class table `org0/org1/org2/upfx` | — |
