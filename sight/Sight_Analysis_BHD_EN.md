# Delta Force: Black Hawk Down — Weapon Sight Flags Analysis

> **Target**: `DFBHD.exe` (PE32 / x86, ImageBase `0x00400000`, MD5 `d6f51ad03ca62f040586b8b5e3ca8181`)
> **Method**: Ghidra static decompilation + raw file byte checks + Unicorn function-level emulation
> **Notice**: For study, research and single-player modding only. Do not use for online cheating or commercial purposes.

---

## 1. Summary

Weapon definition flags live at `+0x28`:

| Bit | Name | String address |
|---|---|---|
| bit0 | `Scoped` | `0x00642998` |
| bit1 | `Sighted` | `0x00642990` |

Aim validity is decided by `FUN_0052ce00`. Only while **moving** does it additionally require `Sighted`: if the player is moving and `Sighted` is 0, it returns 0 immediately. Scoped weapons therefore cannot aim while moving, while Sighted weapons can.

The zoom factor comes from `def+0x34` (`scope_max_mag`, minimum 2) and is read by `FUN_00488260`; it is independent of the aim gate above.

---

## 2. Key Addresses

| Item | Address / offset |
|---|---|
| Aim check | `FUN_0052ce00` |
| Scoped accessor | `FUN_00488d90` → `def+0x28 & 1` |
| Sighted accessor | `FUN_00488dc0` → `def+0x28 & 2` |
| Reload check | `FUN_00488df0` → `weapon+0x2C == 4` |
| Moving bits | `entity+0x100 & 0x180000` |
| Zoom factor | `def+0x34`, written to `weapon+0x10`, min 2 |
| Patch site | VA `0x0052CE6A`: `74 12` → `90 90` |

Pointer chain: `DAT_0096c290` (player entity) `+0xDC` → weapon object `+0x38` → weapon definition. Both accessors also require the aim state `DAT_0096c3e0` to be non-zero.

---

## 3. Decision Flow

Decompiled `FUN_0052ce00`:

```c
uVar2 = 1;
if (!player || !weapon || !def) return 0;
if (FUN_00488df0()) return 0;                       // reloading
if (!(player->flags20 & 0x2004) && (DAT_009f2128 || !DAT_007f2dd0)) {
    if (player->flags100 & 0x180000) {              // moving
        if (!FUN_00488dc0()) goto fail;             // moving and not Sighted -> fail
    }
    if (FUN_00488d90()) goto ok;                    // Scoped and aiming
    if (FUN_00488dc0()) goto ok;                    // Sighted and aiming
}
fail: uVar2 = 0;
ok:
    if (!FUN_00488dc0() && (player->flags20 & 0x20000) &&
        player->zoom < DAT_00b63374 - 0x7333) uVar2 = 0;
return uVar2;
```

The moving gate only accepts `Sighted`; Scoped is rejected in the moving branch.

---

## 4. Patch

`0x0052CE6A` is the `JZ +0x12` of the failure branch:

```
0x0052CE63  E8 58 BF F5 FF     call FUN_00488dc0   ; Sighted
0x0052CE68  85 C0              test eax,eax
0x0052CE6A  74 12              jz   0x0052CE7E     ; <- patch site
0x0052CE6C  E8 1F BF F5 FF     call FUN_00488d90   ; Scoped
```

Replacing it with `90 90` removes the moving restriction; the Scoped / Sighted checks that follow still decide validity:

| Case | Original | Patched |
|---|---|---|
| Scoped moving | 0 | **1** |
| Scoped stationary | 1 | 1 |
| Sighted moving | 1 | 1 |
| No sights moving | 0 | 0 |
| Reloading | 0 | 0 |
| Not aiming | 0 | 0 |

Only the movement restriction is removed; zoom, reload and state machine logic are unchanged.

File level (in this build `.text` RVA equals file offset):

```
File offset 0x12CE6A: 74 12 -> 90 90
Context: 85 C0 [74 12] E8 1F BF F5 FF
```

---

## 5. Verification

Unicorn function-level emulation (`FUN_0052ce00`, original):

```
aim scoped stationary: 1 PASS
aim scoped moving:     0 PASS
aim sighted moving:    1 PASS
aim no sight:          0 PASS
```

After writing `74 12 -> 90 90` into emulated code:

```
scoped moving (patched):       1 PASS
scoped moving not aiming:      0 PASS
scoped moving reloading:       0 PASS
sighted moving unchanged:      1 PASS
no sight moving unchanged:     0 PASS
no sight stationary unchanged: 0 PASS
RESULT: PASS
```

---

## 6. Plugin

`BHD_Sight.asi` verifies the target bytes at RVA `0x12CE6A` on load and writes `90 90`; if they do not match, it falls back to a unique signature scan and otherwise only logs, leaving memory untouched.

- Loader: `dinput8.dll` proxy scanning `<game dir>\scripts\*.asi`
- Config: `BHD_Sight.ini` → `[Options] ScopedMoveAim=1` (0 = off)
- Logs: `scripts\BHD_Sight.log`, `dinput8_proxy.log`

Install: copy `bin\dinput8.dll` into the game root, and the whole `bin\scripts` folder into the game root.

---

## 7. Address Cheat Sheet

| Name | Address | Note |
|---|---|---|
| Aim check | `0x0052CE00` | returns 1 when aiming is allowed |
| Scoped accessor | `0x00488D90` | `def+0x28 & 1` |
| Sighted accessor | `0x00488DC0` | `def+0x28 & 2` |
| Reload check | `0x00488DF0` | `weapon+0x2C == 4` |
| Zoom factor | `0x00488260` | reads `def+0x34`, min 2 |
| Patch site | `0x0052CE6A` | `74 12` → `90 90` |
| Weapon flags | `def+0x28` | bit0 Scoped / bit1 Sighted |
