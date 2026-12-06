#!/usr/bin/env python3
"""Patch DFBHD.exe so organic characters lose a limb on every hit.

Usage:
    python patch_bhd_dismember_anyhit.py [DFBHD.exe] [--target ai|both] [--no-alive] [--yes]

What it changes:
  1. The limb-severing block in the organic (AI) damage handler
     FUN_00402CA0 is gated by two health checks and by the corpse flag
     (entity +0x20 bit 2).  The health checks are removed when alive
     dismemberment is enabled (default), and the corpse flag check is
     always removed, so dead bodies keep losing limbs.
  2. The same change is optionally applied to the player handler
     FUN_00403080 (--target both).
  3. A small code cave guard skips the block when the hit part was
     already severed, preventing endless empty debris copies.
  4. The NULL-check fixes that are required when NoDismember is
     removed from items.def are kept (injected when missing), including
     the render-list predicate FUN_00409B90, the LOD selector
     FUN_0040B830 and the list search FUN_0040DB20 that dereference a
     NULL model pointer once many debris entities exist.

The game directory is never modified; the patched file is written next
to the input executable.
"""

import argparse
import hashlib
import os
import struct
import sys

IMAGE_BASE = 0x400000

# Original handler code.
AI_GATE_1 = 0x402F0D       # JG -> skip when health > 0
AI_GATE_2 = 0x402F20       # JG -> skip when health > max_health / 2
AI_DEAD = 0x402F29         # JNZ -> skip when corpse flag bit 2 is set
AI_MASK = 0x402FAB         # mov eax,[esi+0x104] start of mask logic
AI_CONT = 0x402FC0         # call FUN_0043c930 (spawn debris copy)
AI_SKIP = 0x403005         # block end

PL_GATE_1 = 0x4032A5
PL_GATE_2 = 0x4032B8
PL_DEAD = 0x4032C1
PL_MASK = 0x403343
PL_CONT = 0x403358
PL_SKIP = 0x40339D

# Code caves inside the zero-filled tail of the first .text section.
CAVE_AI = 0x5E4A00
CAVE_PL = 0x5E4A40

# Crash fixes delivered with the earlier dismember analysis.
FIX1_HOOK = 0x40DA6A
FIX1_CAVE = 0x5E4932
FIX1_ORIG = bytes.fromhex("83 B8 3C 01 00")
FIX1_CAVE_BYTES = bytes.fromhex(
    "85 C0"
    "74 13"
    "81 B8 3C 01 00 00 7E 00 00 00"
    "75 07"
    "C7 45 F8 01 00 00 00"
    "E9 2C 91 E2 FF"
)
FIX2_HOOK = 0x402FC0
FIX2_CAVE = 0x5E4972
FIX2_ORIG = bytes.fromhex("E8 6B 99 03 00")
FIX2_CAVE_BYTES = bytes.fromhex(
    "E8 B9 7F E5 FF"
    "85 C0"
    "74 05"
    "E9 45 E6 E1 FF"
    "83 C4 04"
    "E9 7D E6 E1 FF"
)

# Render-list predicate FUN_00409B90 dereferences entity->model (+0x38)
# without checking it for NULL. Heavy debris spawning can leave an entity
# with a NULL model in the render list.
PRED_HOOK = 0x409B9C
PRED_CAVE = 0x5E4A80
PRED_ORIG = bytes.fromhex("83 B8 3C 01 00 00 7E")
PRED_CAVE_BYTES = bytes.fromhex(
    "85 C0"
    "74 0C"
    "83 B8 3C 01 00 00 7E"
    "75 03"
    "33 C0"
    "C3"
    "B8 01 00 00 00"
    "C3"
)

# LOD selection FUN_0040B830 reads model +0x158/+0x156 without a NULL check.
LOD_HOOK = 0x40B874
LOD_CAVE = 0x5E4AA0
LOD_ORIG = bytes.fromhex("66 8B 88 58 01 00 00")

# List search FUN_0040DB20 compares model +0x13C without a NULL check.
SEL_HOOK = 0x40DB50
SEL_CAVE = 0x5E4AC0
SEL_ORIG = bytes.fromhex("39 98 3C 01 00 00")


def build_sel_cave(cave_va):
    code = bytearray.fromhex("85 C0 74 0B 39 98 3C 01 00 00")
    code += b"\xE9" + rel32(0x40DB56, cave_va + 15)
    code += b"\xE9" + rel32(0x40DB58, cave_va + 20)
    assert len(code) == 0x14, len(code)
    return bytes(code)


def build_lod_cave(cave_va):
    code = bytearray.fromhex(
        "85 C0"
        "74 18"
        "66 8B 88 58 01 00 00"
        "66 81 F9 FF FF"
        "66 8B 80 56 01 00 00"
    )
    code += b"\xE9" + rel32(0x40B887, cave_va + 0x1C)
    code += b"\x5D\xC3"
    assert len(code) == 0x1E, len(code)
    return bytes(code)

GATE_ORIG_1 = bytes.fromhex("0F 8F F2 00 00 00")
GATE_ORIG_2 = bytes.fromhex("0F 8F DF 00 00 00")
DEAD_ORIG = bytes.fromhex("0F 85 D6 00 00 00")
MASK_ORIG = bytes.fromhex("8B 86 04 01 00 00")


def md5(data):
    return hashlib.md5(data).hexdigest().upper()


def rel32(target, next_ip):
    return struct.pack("<i", target - next_ip)


class PEImage:
    def __init__(self, data):
        self.data = bytearray(data)
        if self.data[:2] != b"MZ":
            raise ValueError("not an MZ executable")
        pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        if self.data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("missing PE signature")
        self.image_base = struct.unpack_from("<I", self.data, pe + 24 + 28)[0]
        if self.image_base != IMAGE_BASE:
            raise ValueError("unexpected image base 0x%X" % self.image_base)
        nsec = struct.unpack_from("<H", self.data, pe + 6)[0]
        opt_size = struct.unpack_from("<H", self.data, pe + 20)[0]
        self.sections = []
        for i in range(nsec):
            off = pe + 24 + opt_size + i * 40
            name = self.data[off:off + 8].rstrip(b"\0").decode("latin1")
            vsize, va, rawsize, rawptr = struct.unpack_from("<IIII", self.data, off + 8)
            self.sections.append((name, va, vsize, rawptr, rawsize))

    def rva_to_off(self, rva):
        for name, va, vsize, rawptr, rawsize in self.sections:
            if va <= rva < va + max(vsize, rawsize):
                return rawptr + (rva - va)
        raise ValueError("RVA 0x%X is not mapped" % rva)

    def off(self, va):
        return self.rva_to_off(va - self.image_base)

    def read(self, va, size):
        off = self.off(va)
        return bytes(self.data[off:off + size])

    def write(self, va, blob):
        off = self.off(va)
        self.data[off:off + len(blob)] = blob


def build_cave(cave_va, cont, skip):
    """Mask logic + skip-when-empty guard, 35 bytes."""
    code = bytearray()
    code += bytes.fromhex("8B 86 04 01 00 00")   # mov eax,[esi+0x104]
    code += bytes.fromhex("8B C8")                # mov ecx,eax
    code += bytes.fromhex("F7 D1")                # not ecx
    code += bytes.fromhex("23 D9")                # and ebx,ecx
    code += bytes.fromhex("85 DB")                # test ebx,ebx
    code += bytes.fromhex("74 0E")                # jz skip_jmp
    code += bytes.fromhex("0B C3")                # or eax,ebx
    code += bytes.fromhex("56")                   # push esi
    code += bytes.fromhex("89 86 04 01 00 00")    # mov [esi+0x104],eax
    code += b"\xE9" + rel32(cont, cave_va + 0x1E)
    code += b"\xE9" + rel32(skip, cave_va + 0x23)
    assert len(code) == 0x23, len(code)
    return bytes(code)


def install_gate_fix(img, label, gate1, gate2, dead_gate, mask_site, cont, skip, cave_va, alive=True):
    targets = []
    if alive:
        targets += [(gate1, GATE_ORIG_1), (gate2, GATE_ORIG_2)]
    targets.append((dead_gate, DEAD_ORIG))
    for va, expected in targets:
        cur = img.read(va, 6)
        if cur != expected:
            raise ValueError("%s: unexpected bytes at 0x%X: %s" % (label, va, cur.hex(" ")))
        img.write(va, b"\x90" * 6)

    cave = build_cave(cave_va, cont, skip)
    if img.read(cave_va, len(cave)) not in (b"\x00" * len(cave), cave):
        raise ValueError("%s: code cave 0x%X is occupied" % (label, cave_va))
    img.write(cave_va, cave)

    cur = img.read(mask_site, 6)
    hook = b"\xE9" + rel32(cave_va, mask_site + 5) + b"\x90"
    if cur not in (MASK_ORIG, hook):
        raise ValueError("%s: unexpected bytes at 0x%X: %s" % (label, mask_site, cur.hex(" ")))
    img.write(mask_site, hook)


def install_crash_fix(img, hook_va, cave_va, orig, cave_bytes, hook_len=5):
    cur_hook = img.read(hook_va, hook_len)
    cur_cave = img.read(cave_va, len(cave_bytes))
    hook = b"\xE9" + rel32(cave_va, hook_va + 5) + b"\x90" * (hook_len - 5)
    if cur_hook == hook and cur_cave == cave_bytes:
        return False
    if cur_hook != orig:
        raise ValueError("crash fix: unexpected bytes at 0x%X: %s" % (hook_va, cur_hook.hex(" ")))
    if cur_cave not in (b"\x00" * len(cave_bytes), cave_bytes):
        raise ValueError("crash fix: code cave 0x%X is occupied" % cave_va)
    img.write(cave_va, cave_bytes)
    img.write(hook_va, hook)
    return True


def find_exe(explicit):
    if explicit:
        path = os.path.abspath(explicit)
        if not os.path.isfile(path):
            raise SystemExit("找不到文件: %s" % path)
        return path
    cwd = os.getcwd()
    for name in ("DFBHD.exe", "dfbhd.exe"):
        path = os.path.join(cwd, name)
        if os.path.isfile(path):
            return path
    raise SystemExit("当前目录没有 DFBHD.exe，请把 exe 路径作为参数传入。")


def choose_target(target):
    if target:
        return target
    print("请选择修改范围：")
    print("  1. 只对 AI 士兵（推荐）")
    print("  2. AI 士兵 + 玩家")
    print("  0. 取消")
    while True:
        try:
            choice = input("输入序号: ").strip()
        except EOFError:
            return "ai"
        if choice == "1":
            return "ai"
        if choice == "2":
            return "both"
        if choice == "0":
            raise SystemExit("已取消。")
        print("请输入 1、2 或 0。")


def main():
    parser = argparse.ArgumentParser(description="Enable per-hit dismemberment in DFBHD.exe")
    parser.add_argument("exe", nargs="?", help="path to DFBHD.exe")
    parser.add_argument("--target", choices=("ai", "both"), help="ai (default) or both")
    parser.add_argument("--no-alive", action="store_true", help="only corpses lose limbs")
    parser.add_argument("--yes", action="store_true", help="skip the target prompt")
    args = parser.parse_args()

    src = find_exe(args.exe)
    target = args.target if args.target else ("ai" if args.yes else choose_target(None))
    alive = not args.no_alive

    raw = open(src, "rb").read()
    print("输入: %s" % src)
    print("MD5 : %s" % md5(raw))
    img = PEImage(raw)

    done = []
    if install_crash_fix(img, FIX1_HOOK, FIX1_CAVE, FIX1_ORIG, FIX1_CAVE_BYTES):
        done.append("判空修复 1 (0x40DA6A)")
    if install_crash_fix(img, FIX2_HOOK, FIX2_CAVE, FIX2_ORIG, FIX2_CAVE_BYTES):
        done.append("判空修复 2 (0x402FC0)")
    if install_crash_fix(img, PRED_HOOK, PRED_CAVE, PRED_ORIG, PRED_CAVE_BYTES, 7):
        done.append("判空修复 3 (0x409B9C)")
    if install_crash_fix(img, LOD_HOOK, LOD_CAVE, LOD_ORIG, build_lod_cave(LOD_CAVE), 7):
        done.append("判空修复 4 (0x40B874)")
    if install_crash_fix(img, SEL_HOOK, SEL_CAVE, SEL_ORIG, build_sel_cave(SEL_CAVE), 6):
        done.append("判空修复 5 (0x40DB50)")

    install_gate_fix(img, "AI", AI_GATE_1, AI_GATE_2, AI_DEAD, AI_MASK, AI_CONT, AI_SKIP, CAVE_AI, alive)
    done.append("AI 命中即断肢（%s）(FUN_00402CA0)" % ("活体+尸体" if alive else "仅尸体"))
    if target == "both":
        install_gate_fix(img, "PLAYER", PL_GATE_1, PL_GATE_2, PL_DEAD, PL_MASK, PL_CONT, PL_SKIP, CAVE_PL, alive)
        done.append("玩家命中即断肢（%s）(FUN_00403080)" % ("活体+尸体" if alive else "仅尸体"))

    stem, ext = os.path.splitext(src)
    suffix = "_dismember_ai" if target == "ai" else "_dismember_both"
    out = stem + suffix + ext
    with open(out, "wb") as f:
        f.write(img.data)

    print("已应用：")
    for item in done:
        print("  - " + item)
    print("输出: %s" % out)
    print("MD5 : %s" % md5(bytes(img.data)))
    print("注意：无需修改游戏安装目录，手动复制输出的 exe 即可。")


if __name__ == "__main__":
    main()
