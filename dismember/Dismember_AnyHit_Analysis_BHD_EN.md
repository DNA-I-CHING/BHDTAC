# BHD Per-Hit and Corpse Dismemberment Analysis

- Target: `DFBHD.exe` (Delta Force: Black Hawk Down)
- MD5: `D6F51AD03CA62F040586B8B5E3CA8181`
- Image base: `0x00400000`
- Tools: Ghidra (static decompilation/xrefs), Unicorn (function-level verification), MSVC x86 (ASI build)
- Deliverables: `BHD_Dismember.asi`, INI configuration, Python patch script, this report

---

## 1. Summary

1. The limb-severing logic lives inside the per-hit entity event handler; it is not a death-only function.
2. The original game only severs a limb at death because the block is guarded by three conditions:
   - skip when `health > 0`;
   - skip when `health > max_health / 2`;
   - skip when bit 2 of entity `+0x20` (corpse flag) is set.
3. NOPing those guards makes every valid hit sever the hit body part, including hits on corpses.
4. `NoDismember` is stored as bit `0x800000` of the item definition at `+0x34` by the `items.def` parser. Renaming the parser keyword at runtime (`0x63AD74`) disables every `NoDismember` line without editing `items.def`.
5. A given body part can only be severed once; the mask at `+0x104` enforces this. Other parts can still be severed afterwards.
6. Heavy debris spawning exposes NULL-model dereferences at several points in the render/scene path; three crashes were observed in game (`0x00409B9C`, `0x0040B874`, `0x0040DB50`), and the patch now contains five NULL-check fixes in total.

---

## 2. Runtime Data Structures

### 2.1 Entity

| Offset | Meaning |
|---|---|
| `+0x20` | State flags. bit0 is tested at the dismember gate (not related to death, left untouched); **bit2 = corpse/dead flag**; bit3 is a secondary corpse-state bit |
| `+0x24` | Pointer to item/unit definition record |
| `+0x38` | Model record pointer |
| `+0xE2` | Current health (signed 16-bit) |
| `+0x104` | Severed body-part mask (one bit per body zone) |
| `+0x22C` | Event callback pointer (hit/death events) |

Writers of the corpse bit2:

- `FUN_00402A30` (the `loco` type handler) at `0x00402AC3`:
  ```
  if (*(short *)(entity + 0xE2) < 1) {
      FUN_0043E2D0(entity);
      *(uint *)(entity + 0x20) |= 4;     // set corpse flag
      *(int  *)(entity + 0x16C) = 0;
      ...
  }
  ```
- `FUN_004027D0` at `0x0040295D` sets `0x0C` (bit2 + bit3) in the forced-death branch.

So one update tick after death, bit2 is 1 and the original dismember block is skipped.

### 2.2 Hit Record

Global hit record: `DAT_009d7178`, filled by `FUN_00494120`.

| Offset | Meaning |
|---|---|
| `+0x30` | Damage of this hit |
| `+0x38` | Hit body-part index (from impact record `+0x7C`, 1–13) |
| `+0x40` | Attacker/weapon object pointer |
| `+0x48` | Victim entity pointer |

`FUN_00494110()` is just an accessor returning `&DAT_009d7178`.

### 2.3 Type Callback Table

Table entries start at `0x0061F4E0`, 0x18 bytes each: 8-byte name + four function pointers.

| Name | First pointer | Purpose |
|---|---|---|
| `org0` (0x61F510) | `0x00402CA0` | AI organic hit/death handler |
| `org1` (0x61F528) | `0x00402CA0` | Same |
| `plyr` (0x61F540) | `0x00403080` | Player handler |

The first pointer of `org0` / `org1` / `plyr` is what `[entity + 0x22C]` points to.

### 2.4 NoDismember

- Keyword string: `0x0063AD74` = `"NoDismember"`, 12-byte buffer (`0x63AD74`–`0x63AD7F`); `"FastRope"` follows at `0x63AD80`.
- Parser: `FUN_00464350`, referencing the string at `0x00465EED` and calling `strcmp`.
- On match, `0x00465F17` executes:
  ```
  or dword ptr [def + 0x34], 0x800000
  ```
- The corresponding check inside the dismember block (AI handler, `0x00402EF6`):
  ```
  test dword ptr [def + 0x34], 0x800000
  jnz  skip
  ```

This string has exactly one cross-reference; renaming it at runtime affects no other system.

---

## 3. Hit Call Chain

```
FUN_00491060 / FUN_00491490 / FUN_0043FF30
        │
        ▼
FUN_004907E0(attacker object, victim entity, impact info)
        │   ├─ compute damage
        │   ├─ health -= damage (only while health > 0)
        │   └─ call [victim + 0x22C](victim, 1, 0)   ← on every damage
        ▼
FUN_00402CA0 (org0/org1) or FUN_00403080 (plyr)
        │
        ├─ read hit part / attacker from DAT_009d7178
        ├─ hit/death presentation, blood, debris direction
        └─ dismember block (guarded by health and bit2)
```

Key point: event `1` is invoked in `FUN_004907E0` after damage application and outside any `health <= 0` branch, so **ordinary hits also reach `FUN_00402CA0`**. The original death-only behaviour comes entirely from the guards inside the dismember block.

---

## 4. Full Dismember Conditions

AI handler `FUN_00402CA0`, block starts at `0x00402EC9`:

| Address | Condition | Original behaviour |
|---|---|---|
| `0x00402EC9` | `DAT_009f2190 != 0` | Global gore/dismember switch must be on |
| `0x00402ED9` | `TEST BL,1` | Skip if bit0 set (not death-related; left as is) |
| `0x00402EE8` | `hit part > 0` | Skip if part is invalid |
| `0x00402EF6` | `def+0x34 & 0x800000 == 0` | Skip if `NoDismember` |
| `0x00402F03` | `health > 0` → skip | **NOPed by this patch** |
| `0x00402F13` | `health > max/2` → skip | **NOPed by this patch** |
| `0x00402F26` | `TEST BL,4` | **Corpse flag bit2, NOPed by this patch** |
| `0x00402F2F` | `EBX = 1 << part` | Seed zone bit |
| `0x00402F39` | `switch(part-1)` (13 cases, table `0x00403020`) | OR group mask into EBX |
| `0x00402FAB` | `EBX &= ~entity->+0x104` | Drop already-severed parts |
| `0x00402FC0` | `FUN_0043C930(entity)` | Copy entity to create debris object |
| `0x00402FC5` | `debris+0x104 = ~EBX` | Debris shows only the newly severed part |
| `0x00402FBA` | `entity+0x104 |= EBX` | Hide severed parts on the original |

Player handler `FUN_00403080` has the same layout:

| Address | Purpose |
|---|---|
| `0x004032A5` | `health > 0` skip |
| `0x004032B8` | `health > max/2` skip |
| `0x004032C1` | corpse bit2 skip |
| `0x00403343` | mask entry |
| `0x00403358` | call `FUN_0043C930` |
| `0x0040339D` | block end |

`FUN_0043C930`:

- Finds a free slot in the matching entity table and copies `0xA7` dwords (`0x29C` bytes) of the entity record;
- Returns `NULL` when all slots are used;
- For organic types it calls the entity registration helper and, under a specific definition flag, copies model/attachment data.

---

## 5. Explaining the Observed Behaviour

- **"Only once"**: the original block requires `health < 1`, i.e. it only runs on the killing hit. The entity then becomes a corpse and never gets another chance.
- **"Cannot dismember after death"**: `FUN_00402A30` sets bit2 of `+0x20` on death, and the block explicitly skips bit2 at `0x00402F26`.
- **"Alive can keep dismembering"** (after the first patch): health guards were removed, but the bit2 guard remained, so live entities worked and corpses did not.

---

## 6. Patch Design

### 6.1 Gate NOPs

The health gates are only NOPed when `AliveAnyHit=1`; the corpse-flag gate is always NOPed.

| Handler | Address | Original bytes | Replacement |
|---|---|---|---|
| AI | `0x00402F0D` | `0F 8F F2 00 00 00` | `90` × 6 |
| AI | `0x00402F20` | `0F 8F DF 00 00 00` | `90` × 6 |
| AI | `0x00402F29` | `0F 85 D6 00 00 00` | `90` × 6 |
| Player | `0x004032A5` | `0F 8F F2 00 00 00` | `90` × 6 |
| Player | `0x004032B8` | `0F 8F DF 00 00 00` | `90` × 6 |
| Player | `0x004032C1` | `0F 85 D6 00 00 00` | `90` × 6 |

### 6.2 Empty-Mask Guard (Code Cave)

Without a guard, repeatedly shooting an already-severed part makes `EBX = 0`, yet the original code still spawns a debris entity that hides every part. The mask entry `0x00402FAB` (player: `0x00403343`) is redirected into a code cave:

```asm
; cave @ 0x005E4A00 (AI) / 0x005E4A40 (player)
mov  eax, [esi+0x104]
mov  ecx, eax
not  ecx
and  ebx, ecx
test ebx, ebx
jz   .no_new_part
or   eax, ebx
push esi
mov  [esi+0x104], eax
jmp  0x00402FC0          ; continue to debris spawn
.no_new_part:
jmp  0x00403005          ; skip the block
```

### 6.3 NULL-Check Fixes (five in total)

Removing `NoDismember` and spawning debris on every hit raises entity/model table pressure and leaves debris entities with a NULL model pointer. Three in-game crashes were observed; five NULL-dereference paths are now guarded:

| # | Address | Location | Protection | Code cave |
|---|---|---|---|---|
| 1 | `0x0040DA6A` | `FUN_0040D900` (inlined) | skip the model `+0x13C` compare when the related-object lookup returns NULL | `0x005E4932` |
| 2 | `0x00402FC0` | AI sever block | skip the `+0x104` write when `FUN_0043C930` returns NULL (table full) | `0x005E4972` |
| 3 | `0x00409B9C` | `FUN_00409B90` render predicate | NULL model dereferenced at `+0x13C` | `0x005E4A80` |
| 4 | `0x0040B874` | `FUN_0040B830` LOD selection | NULL model dereferenced at `+0x158` / `+0x156` | `0x005E4AA0` |
| 5 | `0x0040DB50` | `FUN_0040DB20` list search | NULL model compared at `+0x13C == 0x7E` | `0x005E4AC0` |

Fixes 1 and 2 came from the earlier static analysis; 3, 4 and 5 were exposed by three in-game `SYSDUMP` files. All five are installed unconditionally, independent of `AiAnyHit` / `PlayerAnyHit` / `AliveAnyHit`.

### 6.4 Render-List NULL-Model Guard (`0x00409B9C`)

An in-game crash dump showed:

| Item | Value |
|---|---|
| EIP | `0x00409B9C` |
| Instruction | `cmp dword ptr [eax+0x13C], 0x7E` |
| Read address | `0x0000013C` (EAX = 0) |

`FUN_00409B90` is a render-list predicate:

```
if ((*(byte *)(entity + 0x20) & 1) == 0 &&
    *(int *)(entity->model + 0x13C) == 0x7E)
    return 0;
return 1;
```

Its caller `FUN_0040DBF0` walks the scene object list and sorts it by camera distance; any entity in that list with a NULL model pointer (`+0x38`) dereferences `+0x13C` here.

Where the NULL model comes from: `FUN_0043C930` registers the debris copy first and only then checks the registered model pointer:

```
角色实体注册_按更新函数(copy);
if (copy->model == NULL)
    return NULL;          // entity already remains in the table, model is NULL
```

Per-hit dismemberment greatly increases the chance of hitting this path. The original game only creates one debris copy on the killing hit; spawning copies on every hit raises pressure on the entity table (type 3 holds at most 0x100 entries) and on model cloning.

Fix: replace the 7-byte `cmp` at `0x00409B9C` with a jump into a code cave at `0x005E4A80`; when the model is NULL, return 1 ("not the special model") instead of dereferencing:

```asm
; cave @ 0x005E4A80
test eax, eax
jz   .not_special
cmp  dword ptr [eax+0x13C], 0x7E
jne  .not_special
xor  eax, eax
ret
.not_special:
mov  eax, 1
ret
```

The immediate-compare form (`== 0x7E`) exists in only two places: `0x00409B9C` (this function) and `0x0040DA6A` (already handled by NULL-check fix 1). A register-compare variant at `0x0040DB50` is covered in 6.6.

### 6.5 LOD Selection NULL-Model Guard (`0x0040B874`)

Second in-game crash:

| Item | Value |
|---|---|
| EIP | `0x0040B874` |
| Instruction | `mov cx, word ptr [eax+0x158]` |
| Read address | `0x00000158` (EAX = 0) |

`FUN_0040B830` selects a LOD from distance/model type. It takes the first object from the scene list, follows `+4` to the entity and `+0x38` to the model, then reads model `+0x158` / `+0x156` directly. The entity pointer is checked; the model pointer is not. Its caller is `FUN_0040B140` (LOD selection), part of the same render path as 6.4.

Fix: replace the 7-byte `mov cx,[eax+0x158]` at `0x0040B874` with a jump into the cave at `0x005E4AA0`:

```asm
; cave @ 0x005E4AA0
test eax, eax
jz   .null
mov  cx, [eax+0x158]
cmp  cx, 0xFFFF
mov  ax, [eax+0x156]
jmp  0x0040B887          ; resume at the original jz
.null:
pop  ebp                 ; ST0 already holds the function's default return value
ret
```

A NULL model returns the default value; a valid model replays the overwritten instructions and resumes, with the flags from `cmp` still consumed by the following `jz`.

### 6.6 List-Search NULL-Model Guard (`0x0040DB50`)

Third in-game crash:

| Item | Value |
|---|---|
| EIP | `0x0040DB50` |
| Instruction | `cmp dword ptr [eax+0x13C], ebx` (EBX = 0x7E) |
| Read address | `0x0000013C` (EAX = 0) |

`FUN_0040DB20` walks the scene object list looking for a special object with `model+0x13C == 0x7E`, then clears a group of state fields. It checks the entity pointer and entity `+0x20` bit0, but not the model pointer.

Fix: replace the 6-byte `cmp` at `0x0040DB50` with a jump into the cave at `0x005E4AC0`:

```asm
; cave @ 0x005E4AC0
test eax, eax
jz   .next
cmp  dword ptr [eax+0x13C], ebx
jmp  0x0040DB56          ; resume at the original jz
.next:
jmp  0x0040DB58          ; skip this entry and continue the loop
```

A NULL model counts as "not a match"; a valid model keeps the original comparison and branch behaviour.

---

## 7. ASI Implementation

`BHD_Dismember.asi` applies all changes to the in-process game image at load time; it never touches files on disk.

- Entry: `DllMain` creates a thread that performs the patching.
- Validation:
  - signature `55 8B EC 83 EC 38` at `0x00402CA0`;
  - signature `55 8B EC 83 EC 3C` at `0x00403080`.
  - On mismatch it logs and aborts, so unrelated hosts are never patched.
- Writing: `VirtualProtect(PAGE_EXECUTE_READWRITE)` → write bytes/caves → restore protection → `FlushInstructionCache`.
- Idempotent: if patched bytes are already present, that site is skipped, so it coexists with an already-patched exe.
- Log: `BHD_Dismember.log` next to the ASI.

### 7.1 INI

```ini
[Options]
AiAnyHit=1          ; AI soldiers can lose limbs (alive and dead)
PlayerAnyHit=0      ; the player can lose limbs as well
AliveAnyHit=1       ; 1 = living characters lose limbs; 0 = corpses only
NoDismemberKey=NoDismember
```

With `AliveAnyHit=0`, the two health gates at `0x00402F03` / `0x00402F13` are kept and only the corpse-flag gate is removed: living characters keep their limbs, while corpses (and the killing hit) still sever.

### 7.2 Keyword Rename

When `NoDismemberKey` differs from the default, the ASI overwrites `"NoDismember"` at `0x0063AD74` in place:

- the buffer is 12 bytes, so at most 11 characters plus terminator;
- the whole buffer is zeroed first to avoid leftovers;
- the parser's `strcmp` then no longer matches `NoDismember` lines in `items.def`, so every item behaves as if the property were absent;
- to re-enable `NoDismember` for specific entries, write the configured keyword there instead.

Do not use a keyword that already exists in `items.def` (e.g. `NoDie`), or that line will be treated as `NoDismember`.

---

## 8. Verification

### 8.1 Unicorn Function-Level Tests

Execution starts at `0x00402ED9` with a synthetic entity, definition and hit record; the test observes whether control reaches the debris spawn call at `0x00402FC0`:

| Case | Expected | Result |
|---|---|---|
| Original, alive, new part | skip | PASS |
| Patched, alive, new part | spawn | PASS |
| Patched, alive, already severed | skip | PASS |
| Original, corpse (bit2=1), new part | skip | PASS |
| Patched, corpse, new part | spawn | PASS |
| Patched, corpse, already severed | skip | PASS |
| Patched (both), player alive | spawn | PASS |
| Patched (both), player corpse | spawn | PASS |
| Original, player alive | skip | PASS |

### 8.2 ASI vs. exe Patch Equality

A 32-bit test host maps the original exe into memory, calls the ASI export and compares the result with the Python-patched executables:

| Configuration | Output MD5 |
|---|---|
| AI | `A500E481191EEE3143D1070F4841C7E5` |
| AI + player | `4CDE7A65AB43A0E0B0F288782B121516` |

Both are byte-identical to the Python patch output.

### 8.3 Keyword Rename Test

After `BHD_ApplyNoDismemberRename(image, "NoDismX")`, the image at `0x0063AD74` contains:

```
4E 6F 44 69 73 6D 58 00 00 00 00 00   "NoDismX" + five zero bytes
```

### 8.4 Render Predicate NULL-Model Test

Function-level simulation of `FUN_00409B90` with `entity->model = NULL`:

| Case | Original | Patched | Result |
|---|---|---|---|
| NULL model | invalid read of `0x13C` | returns 1 | PASS |
| `model +0x13C == 0x7E` | returns 0 | returns 0 | PASS |
| `model +0x13C != 0x7E` | returns 1 | returns 1 | PASS |

### 8.5 LOD Selection NULL-Model Test

Function-level simulation of `FUN_0040B830`:

| Case | Original | Patched | Result |
|---|---|---|---|
| NULL model | invalid read of `0x158` | returns the default value | PASS |
| `model +0x158 = 0xFFFF` | normal return | normal return | PASS |

### 8.6 List-Search NULL-Model Test

Function-level simulation of `FUN_0040DB20` (one NULL-model entry in the list, no `0x7E` object):

| Case | Original | Patched | Result |
|---|---|---|---|
| NULL model | invalid read of `0x13C` | skips the entry and clears the state | PASS |
| `model +0x13C == 0x7E` | matches the special object | matches the special object | PASS |

---

## 9. Limitations and Risks

- A body part can only be severed once; after all 13 zones are gone, no further debris is created.
- Hiding a large zone (head/torso) can look extreme; this is how the original sever data behaves.
- Each sever copies an entity; heavy sustained fire increases entity count and render cost.
- The debris entity table is limited (type 3: 0x100 slots). When it is exhausted, `FUN_0043C930` returns NULL and a failed model registration can leave a NULL-model entity behind. The patch now guards three consumers on the render/scene path (`0x409B9C`, `0x40B874`, `0x40DB50`), but the total amount of debris is still bounded by the engine table, and further unguarded readers cannot be ruled out.
- The player sever path at `0x0040335D` (`mov [eax+0x104], ebx`) is not NULL-guarded yet; it can only trigger with `PlayerAnyHit=1` and a full entity table.
- Requires the global gore/dismember switch `DAT_009f2190` to be enabled.
- The ASI must load before the game reads `items.def`; normal ASI loaders satisfy this.
- Defaults to AI only (`org0`/`org1`); set `PlayerAnyHit=1` to include the player.

---

## 10. File List

| File | Purpose |
|---|---|
| `BHD_Dismember.asi` | Runtime patch plugin |
| `BHD_Dismember.ini` | Configuration |
| `BHD_Dismember.cpp` | Plugin source |
| `build.bat` | MSVC x86 build script |
| `patch_bhd_dismember_anyhit.py` | On-disk exe patch (static equivalent of the ASI) |
| `使用说明.txt` | End-user installation/configuration guide |
| `Dismember_AnyHit_Analysis_BHD_CN.md` / `_EN.md` | Bilingual report |

The directory containing this report also ships the complete source: `BHD_Dismember.cpp`, `BHD_Dismember.ini`, `build.bat` and `patch_bhd_dismember_anyhit.py`.
