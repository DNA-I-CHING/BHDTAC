# Open the Loadout Menu Anywhere in DFBHD — Analysis Report

Goal: replace "press Shift near the Armory to open the weapon/loadout menu" with "open it anywhere in the game".

Result: **no distance check has to be patched and no close function has to be blocked.** The engine runs a per-frame check that keeps the overlay alive only while the player is inside an armory volume. Its only single-player condition is `player->flags & 0x01000000`. The plugin sets that bit while the menu is open, so the menu stays up exactly like vanilla, and restores the original value on close.

- Target: `DFBHD.exe` (2,547,712 bytes, ImageBase `0x00400000`, `DllCharacteristics=0`, no ASLR)
- Dependencies: none. Runtime patch only — the exe, the `.mnu` files and everything under the game directory stay untouched.

---

## 1. Call chain (forward path)

```
Shift → action dispatcher FUN_00460550
          case 0xD9 / case 0x1ED
            ├─ test player->flags & 0x1000000    (0x004615CE / 0x00461C39)
            ├─ ovl != 0 → FUN_004DC280()   close (toggle)
            └─ ovl == 0 → FUN_004DC1F0("dfvovrly.mnu", 0x004E9990)
                              ├─ FUN_0056F8E0("dfvovrly.mnu")   load menu
                              ├─ FUN_0056F9C0("disable")
                              ├─ callback 0x004E9990
                              │    ├─ [0x00AA82D8] = 1          loadout active
                              │    ├─ kit index from player+0x244
                              │    └─ jmp 0x004E9340            rebuild candidate list
                              ├─ FUN_005704B0("Startup",0)
                              ├─ [0x00A35594] = 1               overlay active
                              └─ ClipCursor
```

In single player `FUN_00425870(0,0,0)` → `FUN_0048B060` takes exactly this branch, so calling it directly produces the same state the player gets at the armory. `FUN_00425830()` is the multiplayer test; in SP (`[0x009F2188]==0`) it **always returns 0** — it is not a distance check.

---

## 2. Key code

### 2.1 The actual armory check (per-frame callback, 0x004EA460)

This is the whole implementation of "walk away and the menu closes", and the reason the overlay vanished one frame after opening.

```
004EA460  A1 90 C2 96 00        mov  eax,[0x0096C290]          ; player entity
004EA465  85 C0                 test eax,eax
004EA467  74 17                 je   0x4EA480                 ; no player → return
004EA469  F7 40 20 00 00 00 01  test dword [eax+0x20],0x1000000
004EA470  75 0E                 jne  0x4EA480                 ; ★ inside armory → return
004EA472  E8 B9 B3 F3 FF        call 0x00425830                ; MP test (always 0 in SP)
004EA477  85 C0                 test eax,eax
004EA479  75 05                 jne  0x4EA480
004EA47B  E9 00 1E FF FF        jmp  0x004DC280                ; otherwise close overlay
004EA480  C3                    ret
```

It is installed as a menu element's per-frame callback:

```
00576EE4  FF D0                 call eax                       ; eax = [element+0xC0]
00576EE6  83 C4 18              add  esp,0x18                  ; ← return address after close
```

That is why the close hook saw `0x00576EE6` three times per frame.

### 2.2 The same bit in the action dispatcher (0x00460550)

```
004615C6  3B C3                 cmp  eax,ebx
004615C8  0F 84 A4 06 00 00     je   0x461C72                 ; player == 0
004615CE  F7 40 20 00 00 00 01  test dword [eax+0x20],0x1000000
004615D5  75 0D                 jne  0x4615E4                 ; at armory → allowed
004615D7  E8 54 42 FC FF        call 0x00425830                ; MP
004615DC  85 C0                 test eax,eax
004615DE  0F 84 8E 06 00 00     je   0x461C72                 ; otherwise: do nothing
004615E4  E8 C7 AC 07 00        call 0x004DC2B0                ; return ovl
004615E9  85 C0                 test eax,eax
004615EB  0F 84 6F 06 00 00     je   0x461C60                 ; closed → open
004615F1  E8 8A AC 07 00        call 0x004DC280                ; open → close
```

`0x00461C39` starts an identical `case`. These two are what can turn a single key press into open + immediate toggle-close.

### 2.3 Overlay open / close

```
004DC1F0  clear 4 UI globals → FUN_0056F580 / FUN_0056F8E0(menu name)
          → FUN_0056F9C0("disable") → call callback(0x004E9990)
          → FUN_005704B0("Startup",0) → [0x00A35594]=1 → ClipCursor

004DC280  68 44 7D 64 00        push 0x00647D44                ; "Startup"
004DC285  E8 ...                call FUN_00570720
          C7 05 94 55 A3 00 00 00 00 00   mov [0x00A35594],0    ; overlay inactive
          E8 ...                call FUN_0056F650
          E9 ...                jmp  FUN_004628B0
```

`FUN_004DC2B0()` is just `return [0x00A35594]`. On the render side (`0x004B79D4` inside `FUN_004B7110`) the loadout frame is drawn only when `ovl != 0 && [0x00AA82D8] != 0`, so `ovl == 0` means the UI is gone.

---

## 3. Two dead ends (kept for the record)

| Attempt | Outcome | Why |
| --- | --- | --- |
| `call 0x004E9990` directly | no effect | It is only the post-load init callback; without loading `dfvovrly.mnu` there is no UI. (Also the entry is `0x004E9990`; an earlier build used `0x004E998F`, off by one byte) |
| Suppressing the per-frame close at `0x004DC280` | menu survived but only when the key was mashed | The "block after N hits" threshold is slow, and blocking leaves the flag set while the menu system is not really in a valid state |

---

## 4. Patch scheme (v5)

Three parts: a render hook for the per-frame tick, a diagnostic close hook, and a temporary flag on the player entity.

### 4.1 Render hook — get a per-frame tick

```
target 0x004B7110   55 8B EC 83 EC 58      push ebp / mov ebp,esp / sub esp,0x58
patch  0x004B7110   E9 <rel32> 90           jmp trampoline (+1 NOP to fill 6 bytes)
resume 0x004B7116

trampoline (VirtualAlloc RWX, must be within ±2GB of the target for E9 rel32)
    55 8B EC 83 EC 58        ; original 6 bytes
    E8 <rel32>               ; call Tick
    E9 <rel32>               ; jmp 0x004B7116
```

### 4.2 Close hook — diagnostics only

```
target 0x004DC280   68 44 7D 64 00          push 0x00647D44 (the whole instruction, exactly 5 bytes)
patch  0x004DC280   E9 <rel32>              jmp trampoline
resume 0x004DC285

trampoline
    68 44 7D 64 00           ; restore push "Startup"
    FF 74 24 04              ; push [esp+4]   ← caller return address
    E8 <rel32>               ; call ProbeClose(caller) -> eax: 1 = cancel close
    83 C4 04                 ; add esp,4
    85 C0                    ; test eax,eax
    75 05                    ; jne cancel
    E9 <rel32>               ; jmp 0x004DC285   normal close
cancel:
    83 C4 04                 ; add esp,4
    C3                       ; ret              cancel close
```

`ProbeClose` logs the caller, and for 400 ms after our own open returns 1 for callers `0x004615F6` / `0x00461C59` (the dispatcher's "already open → close") so one key press cannot be handled twice.

### 4.3 Core — temporarily mark the player as "inside armory"

```c
// VA_PLAYER = 0x0096C290 (current player entity), field +0x20 = flags
#define ENT_FLAGS       0x20
#define FLAG_AT_ARMORY  0x01000000

static DWORD s_player, s_saved;
static bool  s_patched;

static void ArmoryBitOn(DWORD player)
{
    if (!player) return;
    if (s_patched && s_player == player) {
        *(DWORD*)(player + ENT_FLAGS) |= FLAG_AT_ARMORY;   // re-assert every frame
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
    if (s_player && *(DWORD*)VA_PLAYER == s_player) {      // only if the pointer is unchanged
        DWORD* f = (DWORD*)(s_player + ENT_FLAGS);
        *f = (*f & ~FLAG_AT_ARMORY) | (s_saved & FLAG_AT_ARMORY);
    }
    s_patched = false; s_player = 0;
}
```

Open and close:

```c
// open: use the engine's own single-player entry
((void(__cdecl*)(int,int,int))VA_ENTRY)(0, 0, 0);   // FUN_00425870 → SP: FUN_0048B060
ArmoryBitOn(player);                                // set it before the menu's per-frame check
g_openGuard = GetTickCount() + 400;                 // double-toggle guard window

// close: call close-overlay directly, bypassing our own probe
g_bypassBlock = 1;
((void(__cdecl*)(void))VA_CLOSEOVL)();
g_bypassBlock = 0;
ArmoryBitOff();                                     // restore the original flags
```

Per-frame maintenance:

```c
if (s_patched) {
    if (*(int*)VA_OVERLAY != 0 && *(int*)VA_FLAG != 0 && *(DWORD*)VA_PLAYER == s_player)
        ArmoryBitOn(*(DWORD*)VA_PLAYER);    // keep it set if the engine clears it
    else
        ArmoryBitOff();                     // applied / cancelled / ESC / hotkey
}
```

### 4.4 Triggering

- Key follows the in-game binding: record at `0x0062D0B4`, `+0x04` modifier flags, `+0x10` main VK, `+0x12` mouse button, `+0x16` prefix VK. Observed in game: `key=0x10 (VK_SHIFT) / mod=0`.
- Rising edge + 300 ms cooldown + non-null player + health `[player+0xE2] >= 1`.
- Pressing again while open closes it — engine semantics, no extra option.

### 4.5 Signature checks (for version portability)

```
0x00425870 : 55 8B EC A1 88 21 9F 00 85 C0 74 41                    (12)
0x0048B060 : A1 90 C2 96 00 85 C0 74 20 E8 42 12 05 00 85 C0 74 05
             E9 09 12 05 00 68 90 99 4E 00 68 4C A8 63 00 E8 6A 11
             05 00                                                   (38)
0x004DC280 : 68 44 7D 64 00                                         (5)
0x004B7110 : 55 8B EC 83 EC 58                                       (6)
```

Any mismatch aborts installation and is logged, so a patch is never half-applied.

---

## 5. Verification (log)

Before (v4) — opens and is closed immediately:

```
[17:16:22] open via 00425870 (player=0E5254A0, flag=1, ovl=1)
[17:16:22] close-overlay from 00576EE6 (n=1)     ← the menu's per-frame callback keeps asking to close
[17:16:22] close-overlay from 00576EE6 (n=60)
```

After (v5) — stays up:

```
[17:19:5x] open via 00425870 (player=..., flag=1, ovl=1)
[17:19:5x] armory bit ON (flags 00000000 -> 01000000)
[17:19:5x] probe f=1 flag=1 ovl=1                ← no longer closed
[17:19:5x] close-overlay from 004EA194 (n=1)      ← only the apply/cancel path
[17:19:5x] armory bit OFF (flags 01000000 -> 00000000)
```

`0x00576EE6` no longer appears, i.e. the per-frame check at `0x004EA460` lets it through.

---

## 6. Known limits

- Multiplayer: `FUN_00425870` sends network command `0x16`; server-side behaviour for a mid-match loadout change is unverified.
- Not tested inside vehicles, during cinematics, or on the pause screen.
- While the bit is set the engine believes the player is inside an armory volume, so armory HUD prompts may briefly appear; the original value is restored when the menu closes.
- If the player pointer changes before restore, the write is skipped (better to leave one bit set than to write to freed memory).

---

## 7. Deliverables

| File | Purpose |
| --- | --- |
| `BHD_LoadoutAnywhere.cpp` | v5 source |
| `BHD_LoadoutAnywhere.asi` | build output (x86 DLL, ASI is only a rename) |
| `BHD_LoadoutAnywhere.ini` | `[Loadout] Enabled / Key / Mod / Log` |
| `改动说明.md` | per-version iteration log (Chinese) |
| `分析报告_CN.md` / `Analysis_EN.md` | this report |

Build:

```
cl /nologo /LD /O2 /MT /EHsc /utf-8 /D_CRT_SECURE_NO_WARNINGS ^
   BHD_LoadoutAnywhere.cpp /Fe:BHD_LoadoutAnywhere.asi
```
