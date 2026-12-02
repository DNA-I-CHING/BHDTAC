# Joint Operations: Typhoon Rising — Character Gravity Analysis

> **Target**: `jointops.exe` (PE32 / x86 / ImageBase `0x400000`)
> **Method**: Ghidra static decompilation + capstone byte-level verification + Unicorn function-level sandbox
> **Document type**: Reverse-engineering notes / modding reference
> **Disclaimer**: For learning, research, and single-player modding only. Support the official release. Do not use for online cheating or commercial purposes.

---

## Table of Contents

- [1. Summary](#1-summary)
- [2. Target and Environment](#2-target-and-environment)
- [3. Entity Layout](#3-entity-layout)
- [4. Player Gravity](#4-player-gravity)
- [5. AI Gravity](#5-ai-gravity)
- [6. Ground Collision, Landing, and Fall Damage](#6-ground-collision-landing-and-fall-damage)
- [7. Call Chain and Class Tables](#7-call-chain-and-class-tables)
- [8. Unicorn Verification](#8-unicorn-verification)
- [9. Patches](#9-patches)
- [10. Appendix: Address Cheat Sheet](#10-appendix-address-cheat-sheet)

---

## 1. Summary

Character gravity is **not** handled by Havok, ODE, or another third-party physics library. It is a hand-rolled **16.16 fixed-point, per-tick kinematic integrator** inside the game:

| Subject | Update function | Class name | Gravity instruction | Constant |
|---|---|---|---|---|
| Player / human entity | `FUN_004b40e0` | `upfx` | `0x004B7ACF add dword [esi+0xA0], -0xD0` | `-0xD0 = -208` |
| AI organic | `FUN_004b9910` | `org2` | `0x004BF7BF add dword [esi+0xA0], -0x1A0` | `-0x1A0 = -416` |

Key fields:

- `entity + 0xC`: vertical position **Z** (16.16 fixed point)
- `entity + 0xA0`: vertical velocity **Vz** (16.16 fixed point, units per tick)
- `entity + 0x24`: state flags; `0x8000` and `0x100000` **suppress gravity**

The two core steps each tick:

```c
if ((flags & 0x108000) == 0)
    Vz += GRAVITY;      // player -0xD0 / AI -0x1A0
Z += Vz;                // position integration
```

Then `FUN_004b2bd0` performs terrain/ground collision: on contact `Vz` is zeroed and fall damage is settled from the impact speed.

---

## 2. Target and Environment

| Item | Value |
|---|---|
| File | `jointops.exe` |
| Format | PE32 (32-bit x86) |
| ImageBase | `0x00400000` |
| On-disk MD5 | `02d7a9b461efb257ec0aa7c65d9e8d34` (used by the patch script) |
| Code section | `.text`, RVA `0x1000`, file offset equals RVA (`file_off = VA - 0x400000`) |

> The patch script validates the original 10 bytes at each target address before writing. If the version does not match, it aborts instead of corrupting the binary.

---

## 3. Entity Layout

All offsets are relative to the entity base. In decompiled code (`int *param_1`), a field at byte offset `X` appears as `param_1[X / 4]`.

| Offset | Type | Meaning |
|---|---|---|
| `+0x04` | int32 | World X (16.16) |
| `+0x08` | int32 | World Y (16.16) |
| `+0x0C` | int32 | World **Z** (16.16, vertical) |
| `+0x10 .. +0x18` | int32 ×3 | Orientation components |
| `+0x20` | ptr | itemdef / definition data |
| `+0x24` | uint32 | State flags (see §4.5) |
| `+0x2C` | uint32 | Action / physics state flags |
| `+0x80/+0x84/+0x88` | int32 ×3 | Previous position (render interpolation) |
| `+0x8C/+0x90/+0x94` | int32 ×3 | Previous orientation |
| `+0x98` | int32 | Horizontal velocity Vx (16.16/tick) |
| `+0x9C` | int32 | Horizontal velocity Vy (16.16/tick) |
| `+0xA0` | int32 | **Vertical velocity Vz (16.16/tick)** |
| `+0x11E` | int16 | Health |
| `+0x188` | ptr | Animation object |

`FUN_004a88b0` (`org0`) copies `+0x04/+0x08/+0x0C` and `+0x10/+0x14/+0x18` into `+0x80..+0x94`, confirming the layout above.

---

## 4. Player Gravity

### 4.1 Update function

- Function: `FUN_004b40e0`
- Class name: `upfx` (see the `0x82AC00` dispatch table in §7)
- The function has a dedicated branch for the local player `DAT_00b75fc8`, so it is the per-tick controller for player-owned human entities.

### 4.2 Gravity instruction

```asm
; VA 0x004B7AC8
004B7AC8  test eax, 0x108000          ; eax = [entity+0x24]
004B7ACD  jne  004B7AD9               ; grounded / climbing -> skip gravity
004B7ACF  add  dword ptr [esi+0xA0], 0xFFFFFF30   ; Vz += -0xD0 (= -208)
```

### 4.3 Position integration

```asm
; VA 0x004B7CE0
004B7CE0  mov  eax, dword ptr [esi+0xA0]   ; Vz
004B7CEA  add  eax, dword ptr [esp+0x1C]   ; + external/platform vertical delta
004B7CEF  add  dword ptr [esi+0x0C], eax   ; Z += Vz
004B7CF4  call 0x004B2BD0                  ; terrain/ground collision
```

Formula:

```
Vz = Vz - 0xD0
Z  = Z  + Vz
```

`-0xD0 / 65536 ≈ -0.00317 units/tick²`. At roughly 55–60 physics ticks per second this is about `9.6–11.4 units/s²`, the same order of magnitude as standard gravity (world units are not necessarily meters).

### 4.4 Terminal velocity, parachute, fall damage

| Behavior | Address | Details |
|---|---|---|
| Terminal fall speed | `0x004B7C83` | `if (Vz < -0x8000) Vz = -0x8000` |
| Parachute / drag | `0x004B7BFD` | `if (Vz < -0x1C00) Vz += 0x29C` |
| Landing zero | `0x004B7D91` | after ground contact `Vz = 0` |
| Fall damage | `0x004B7D15` | `threshold = dt * -0x421`; `dmg = (threshold - Vz) >> 4`, applied to `+0x11E` |

Fall damage means: once the vertical impact speed exceeds the threshold, the excess (shifted right by 4) becomes damage, capped by current health.

### 4.5 When gravity does not apply

Gravity is gated by the mask `0x108000` in `[entity+0x24]`:

| Bit | Meaning (inferred) | Effect |
|---|---|---|
| `0x100000` | Ground support / standing on an object | skip gravity |
| `0x8000` | Climbing / special attachment | skip gravity |
| `0x2000` | Landed | used for landing state and animation |

So “standing still on the ground” and “climbing a ladder” are not implemented by zeroing gravity, but by these two flag bits skipping the gravity calculation.

---

## 5. AI Gravity

### 5.1 Update function

- Function: `FUN_004b9910`
- Class name: `org2`
- It also reads health `+0x11E`, handles fall damage and landing, and is the per-tick controller for organic AI.

### 5.2 Gravity and integration

```asm
; VA 0x004BF7B8
004BF7B8  test eax, 0x108000
004BF7BD  jne  004BF7C9
004BF7BF  add  dword ptr [esi+0xA0], 0xFFFFFE60   ; Vz += -0x1A0 (= -416)
004BF7C9  mov  eax, 0xFFFF8000
004BF7CE  cmp  dword ptr [esi+0xA0], eax
004BF7D4  jge  004BF7DC
004BF7D6  mov  dword ptr [esi+0xA0], eax           ; terminal velocity clamp
004BF7DC  ...
004BF7EC  add  edx, edx                            ; edx = Vz * 2
004BF7EE  add  dword ptr [esi+0x0C], edx           ; Z += Vz * 2
004BF7F2  call 0x004B2BD0                          ; terrain/ground collision
```

Differences from the player version:

1. Gravity constant `-0x1A0` (player uses `-0xD0`);
2. Position integration uses `Z += Vz * 2` (player uses `Z += Vz`).

### 5.3 Landing and damage

```asm
004BF802  sub  dword ptr [esi+0x0C], eax   ; penetration correction
004BF812  test edx, 0x2000                 ; landed?
004BF839  imul eax, eax, 0xFFFFFBDF        ; dt * -0x421
004BF854  sar  eax, 4                       ; dmg = (threshold - |Vz|) >> 4
004BF864  mov  word ptr [esi+0x11E], cx    ; apply damage
```

> Note: within the AI family, the only clearly confirmed independent gravity integrator is `org2` (`FUN_004b9910`). `org0` (`FUN_004a88b0`) mainly does pose/position interpolation, and `org1` (`FUN_004aff60`) shows no `0x108000` gravity gate. The “AI patch” in this report therefore targets the confirmed `org2` site.

---

## 6. Ground Collision, Landing, and Fall Damage

`FUN_004b2bd0(entity, ...)` returns a “penetration / step” value:

- Return `≤ 0`: push the entity out of the ground (`Z -= penetration`), settle fall damage, then zero `Vz`.
- Return `> 0xF000`: treat as a standable surface/step, set `+0x24 |= 0x2000` (landed flag), and switch to the landing animation.

This explains why corpses still fall after death: **the vertical integration is not gated by health**. As long as the entity keeps running this update, it keeps accelerating downward until `FUN_004b2bd0` reports ground contact, zeroes `Vz`, and the body settles.

---

## 7. Call Chain and Class Tables

### 7.1 Class registry `0x813000`

Each entry is `0x18` bytes: `name[8]` + 4 function pointers, written into entity `+0x138 / +0x148 / +0x14C / +0x164` by `FUN_00407dc0`.

| Class | `+0x138` | `+0x148` | `+0x14C` | `+0x164` |
|---|---|---|---|---|
| `plyr` | `0x407720` (damage/dismember) | `0x4B1060` (init) | `0x4B0DD0` (get pos/vel) | `0x4C09C0` (network msg) |

### 7.2 Behavior dispatch table `0x82AC00`

Each entry is `12` bytes: `{ function pointer, name[8] }`.

| Class | Function |
|---|---|
| `org0` | `0x4A88B0` |
| `org1` | `0x4AFF60` |
| `org2` | `0x4B9910` (AI gravity) |
| `upfx` | `0x4B40E0` (player/human gravity) |
| `nade` / `rock` / `squib` … | projectiles / effects |

---

## 8. Unicorn Verification

The gravity + integration snippets were emulated in a Unicorn function-level sandbox (`Z = 0x30000`, `Vz = 0` initially):

| Case | Result | Conclusion |
|---|---|---|
| Player, flags = 0 | `Vz = -208`, `Z = 0x2FF30` | gravity −0xD0 applied |
| AI, flags = 0 | `Vz = -416`, `Z = 0x2FCC0` | gravity −0x1A0, `Z += Vz*2` |
| Player, flags = `0x100000` | `Vz = 0`, `Z = 0x30000` | ground support skips gravity |
| Player, flags = `0x8000` | `Vz = 0`, `Z = 0x30000` | climbing skips gravity |

> All intermediate files were kept in `%TEMP%`; the game was never run and the game directory was never modified.

---

## 9. Patches

### 9.1 Patch sites

| Target | VA | File offset | Original bytes | Description |
|---|---|---|---|---|
| Player | `0x004B7ACF` | `0x0B7ACF` | `81 86 A0 00 00 00 30 FF FF FF` | `add [esi+0xA0], -0xD0` |
| AI | `0x004BF7BF` | `0x0BF7BF` | `81 86 A0 00 00 00 60 FE FF FF` | `add [esi+0xA0], -0x1A0` |

Setting the immediate to `0` gives zero gravity:

```
Player: 81 86 A0 00 00 00 00 00 00 00
AI    : 81 86 A0 00 00 00 00 00 00 00
```

Alternatively, overwrite all 10 bytes with `90` (NOP) to remove the addition entirely.

### 9.2 Usage

```bash
# exe in the same directory (most common)
python patch_gravity.py jointops.exe
# then choose 1/2/3/0 and enter a gravity value

# Specify target and a custom gravity value (skip the prompts)
python patch_gravity.py jointops.exe --target player --value -0.001
python patch_gravity.py jointops.exe --target ai --value 0.002
python patch_gravity.py jointops.exe --target both --value 0
```

- The script **hardcodes no installation path** and can be redistributed freely; the source file is supplied by the user or auto-detected.
- Interactive mode asks for the target (`1/2/3/0`), then shows the original gravity as a reference before prompting for a new value; press Enter to use the default `0`.
- Reference: player `-0xD0 (-208) ≈ -0.003174`, AI `-0x1A0 (-416) ≈ -0.006348`; entering the original value restores the default feel.
- The value is 16.16 fixed point in units/tick²: `0` = zero gravity, negative = downward, positive = upward.
- The output is written **next to the source exe** as `jointops_patched_player_g-0.001.exe`, and the original file is **never overwritten**.
- Compatibility: the known VA is validated first; if the offset differs, the 10-byte signature is located uniquely within executable sections; missing or ambiguous signatures abort.

### 9.3 Caveats

1. `upfx` (the player patch) is a **shared human-entity controller**, so it affects every character using that controller, not only the local player.
2. With zero gravity, the upward `Vz` set by a jump is never pulled back, so the character will keep floating upward instead of falling back. This is an inherent consequence of “gravity = 0”.
3. The AI patch targets only `org2` (`FUN_004b9910`). If an AI reuses `upfx`, use the player patch instead.
4. The `nogravity` attribute in `items.def` (`itemdef+0x54 & 0x100` → `entity+0x24 |= 0x8000000` at `0x0040DC4F`) is a different mechanism from the human gravity gate `0x108000`; it is more likely intended for projectiles and map props.

---

## 10. Appendix: Address Cheat Sheet

| Purpose | Address |
|---|---|
| Player update function | `FUN_004b40e0` |
| Player gravity | `0x004B7ACF` |
| Player position integration | `0x004B7CEF` |
| Player terminal velocity clamp | `0x004B7C83` |
| Player landing zero | `0x004B7D91` |
| Player fall damage | `0x004B7D15` |
| AI update function | `FUN_004b9910` |
| AI gravity | `0x004BF7BF` |
| AI position integration | `0x004BF7EE` |
| AI terminal velocity clamp | `0x004BF7D6` |
| AI fall damage | `0x004BF854` |
| Ground collision | `FUN_004b2bd0` |
| Class registry | `0x813000` |
| Behavior dispatch table | `0x82AC00` |

---

*This report is based on static analysis and function-level emulation; it has not been dynamically validated in a live match. Offsets may differ between game versions, so rely on the byte validation performed by the patch script.*
