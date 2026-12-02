#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Joint Operations: Typhoon Rising - 人物重力修改补丁（交互式 / 可移植）
Character gravity patch (interactive / portable)

用法（任选其一）:
    1) python patch_gravity.py jointops.exe      # 同目录下的 exe（相对路径）
    2) python patch_gravity.py "D:\\...\\jointops.exe"
    3) 把 jointops.exe 直接拖到本脚本上
    4) python patch_gravity.py                   # 自动查找，找不到会提示输入
    5) python patch_gravity.py jointops.exe --target player --value -0.001

说明:
    - 不硬编码任何人的安装路径，脚本可随意分发。
    - 只读取原文件；补丁输出到 **源 exe 所在目录**，文件名带 _patched，不覆盖原文件。
    - 交互模式会提示输入目标（玩家/AI）和重力值，支持任意个性化数值。
    - 写入前校验字节；若版本偏移不同，会尝试在全代码段中按唯一字节签名定位。
"""

import argparse
import hashlib
import os
import struct
import sys

BASE_DIR = os.path.dirname(os.path.abspath(__file__))

# 补丁点：VA、原始 10 字节、说明
PATCH_SITES = {
    "player": {
        "va": 0x004B7ACF,
        "expect": bytes.fromhex("81 86 A0 00 00 00 30 FF FF FF"),  # add [esi+0xa0], -0xD0
        "gravity": -0xD0,
        "desc": "player/human gravity (FUN_004b40e0, class upfx)",
    },
    "ai": {
        "va": 0x004BF7BF,
        "expect": bytes.fromhex("81 86 A0 00 00 00 60 FE FF FF"),  # add [esi+0xa0], -0x1A0
        "gravity": -0x1A0,
        "desc": "AI organic gravity (FUN_004b9910, class org2)",
    },
}
INSN_LEN = 10
SCN_MEM_EXECUTE = 0x20000000
NAME_ZH = {"player": "玩家", "ai": "AI", "both": "玩家 + AI"}


def fmt_gravity(v):
    return f"{v:#x} ({v}) ≈ {v / 65536.0:.6f}"


def print_gravity_reference(targets):
    labels = {"player": "玩家  ", "ai": "AI    "}
    print("\n参考：原游戏重力值（16.16 定点，单位/帧²）")
    for t in targets:
        print(f"  {labels[t]}: {fmt_gravity(PATCH_SITES[t]['gravity'])}")
    if len(targets) > 1:
        print("  （两者会使用同一个新数值）")


# ---------------------------------------------------------------- PE helpers
def parse_pe(data):
    if data[:2] != b"MZ":
        raise ValueError("不是有效的 PE 文件（缺少 MZ）")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\x00\x00":
        raise ValueError("不是有效的 PE 文件（缺少 PE 签名）")
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    image_base = struct.unpack_from("<I", data, opt + 28)[0]
    sect = opt + optsz
    sections = []
    for i in range(nsec):
        o = sect + i * 40
        name = data[o:o + 8].rstrip(b"\x00").decode("latin1")
        vsize, vaddr, rawsz, rawptr = struct.unpack_from("<IIII", data, o + 8)
        chars = struct.unpack_from("<I", data, o + 36)[0]
        sections.append((name, vaddr, vsize, rawptr, rawsz, chars))
    return image_base, sections


def va_to_off(va, image_base, sections):
    rva = va - image_base
    for name, vaddr, vsize, rawptr, rawsz, chars in sections:
        if vaddr <= rva < vaddr + vsize:
            off = rawptr + (rva - vaddr)
            if off < rawptr + rawsz:
                return off
    raise ValueError(f"VA {va:#x} 未映射到文件数据")


def find_in_exec(data, image_base, sections, pattern):
    """在可执行段中查找字节签名，返回 [(VA, file_off), ...]。"""
    hits = []
    for name, vaddr, vsize, rawptr, rawsz, chars in sections:
        if not (chars & SCN_MEM_EXECUTE):
            continue
        blob = bytes(data[rawptr:rawptr + rawsz])
        i = blob.find(pattern)
        while i != -1:
            hits.append((image_base + vaddr + i, rawptr + i))
            i = blob.find(pattern, i + 1)
    return hits


def build_patch_bytes(site, value, fill):
    if fill == "nop":
        return b"\x90" * INSN_LEN
    imm = int(round(value * 65536.0)) & 0xFFFFFFFF
    return site["expect"][:6] + struct.pack("<I", imm)


# --------------------------------------------------------- interactive prompt
def ask(prompt):
    try:
        return input(prompt)
    except (EOFError, KeyboardInterrupt):
        return None


def choose_target_console():
    print("=" * 46)
    print(" Joint Ops 人物重力补丁")
    print("=" * 46)
    print("请选择要修改重力的对象：")
    print("  1) 玩家")
    print("  2) AI")
    print("  3) 两者（玩家 + AI）")
    print("  0) 取消")
    while True:
        s = ask("输入 1/2/3/0: ")
        if s is None:
            return None
        s = s.strip().lower()
        if s in ("1", "player", "p"):
            return "player"
        if s in ("2", "ai", "a"):
            return "ai"
        if s in ("3", "both", "b"):
            return "both"
        if s in ("0", "q", "quit", "cancel", ""):
            return None
        print("无效输入，请重新输入。")


def ask_value_console(default=0.0):
    print("\n请输入新的重力值（16.16 定点，单位/帧²）：")
    print("  0 = 零重力；负值向下（如 -0.001）；正值向上")
    print("  输入原值可恢复默认重力")
    while True:
        s = ask(f"重力值 [{default:g}]: ")
        if s is None:
            return None
        s = s.strip()
        if not s:
            return default
        try:
            return float(s)
        except ValueError:
            print("请输入数字，例如 0、-0.001、0.002。")


def autodetect_exe():
    """在脚本目录、当前目录及其常见子目录中查找 jointops.exe。"""
    roots = [BASE_DIR, os.getcwd()]
    subs = ["", "JointOps", "Joint Operations", "JO", os.path.join("Game", "JO")]
    seen = set()
    for root in roots:
        for sub in subs:
            p = os.path.abspath(os.path.join(root, sub, "jointops.exe"))
            if p in seen:
                continue
            seen.add(p)
            if os.path.isfile(p):
                return p
    return None


def resolve_user_path(p):
    """解析用户给的路径：绝对路径直接用；相对路径先按当前目录，再按脚本所在目录。"""
    p = p.strip().strip('"').strip("'")
    if not p:
        return None
    if os.path.isabs(p):
        return os.path.abspath(p) if os.path.isfile(p) else None
    for base in (os.getcwd(), BASE_DIR):
        cand = os.path.abspath(os.path.join(base, p))
        if os.path.isfile(cand):
            return cand
    return None


def ask_source_console():
    print("未自动找到 jointops.exe。")
    while True:
        s = ask("请输入文件名或完整路径（可把文件拖进此窗口；回车取消）: ")
        if s is None:
            return None
        if not s.strip():
            return None
        p = resolve_user_path(s)
        if p:
            return p
        print("文件不存在，请重试。")


# --------------------------------------------------------------------- patcher
def resolve_site(site, name, data, image_base, sections):
    """优先用已知 VA；失败则按唯一字节签名回退。返回 (file_off, via_signature)。"""
    expect = site["expect"]
    prefix = expect[:6]

    try:
        off = va_to_off(site["va"], image_base, sections)
        cur = bytes(data[off:off + INSN_LEN])
        if cur == expect:
            return off, False
        # 已打过补丁：opcode+modrm+disp 相同，仅立即数不同
        if cur[:6] == prefix:
            return off, False
        print(f"[提示] {name}: 已知偏移处字节不同，尝试按签名搜索……")
    except Exception:
        print(f"[提示] {name}: 已知偏移不可用，尝试按签名搜索……")

    hits = find_in_exec(data, image_base, sections, expect)
    if len(hits) == 1:
        print(f"[提示] {name}: 签名唯一定位到 VA {hits[0][0]:#x}")
        return hits[0][1], True
    if not hits:
        raise ValueError(
            f"{name}: 未找到目标指令。\n"
            f"期望签名: {expect.hex(' ')}\n"
            "可能游戏版本不同，或该 exe 已被其他补丁修改。"
        )
    addr_list = ", ".join(f"{va:#x}" for va, _ in hits)
    raise ValueError(f"{name}: 签名命中多处以至于无法确定: {addr_list}")


def run_patch(src, target, value, fill, out):
    data = bytearray(open(src, "rb").read())
    image_base, sections = parse_pe(data)
    print(f"source : {src}")
    print(f"md5    : {hashlib.md5(data).hexdigest()}")
    print(f"base   : {image_base:#x}")

    targets = ["player", "ai"] if target == "both" else [target]
    patches = []
    for t in targets:
        site = PATCH_SITES[t]
        off, _ = resolve_site(site, t, data, image_base, sections)
        cur = bytes(data[off:off + INSN_LEN])
        new = build_patch_bytes(site, value, fill)
        if cur == new:
            print(f"[跳过] {t}: 已经是目标值")
            continue
        patches.append((t, off, cur, new))
        print(f"[OK]   {t}: file {off:#x}")
        print(f"       {cur.hex(' ')}  ->  {new.hex(' ')}")

    if not patches:
        print("没有需要修改的指令（可能已打过同样的补丁）。")
        return None

    for _t, off, _cur, new in patches:
        data[off:off + INSN_LEN] = new

    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, "wb").write(data)
    print(f"output : {out}")
    print(f"md5    : {hashlib.md5(data).hexdigest()}")
    return out


def main():
    ap = argparse.ArgumentParser(description="Joint Ops character gravity patch (portable)")
    ap.add_argument("exe", nargs="?", default=None,
                    help="jointops.exe 路径（也可以直接把文件拖到脚本上）")
    ap.add_argument("--target", choices=["player", "ai", "both"], default=None,
                    help="不指定则在命令行里提示选择")
    ap.add_argument("--value", type=float, default=None,
                    help="gravity in 16.16 units/tick^2 (interactive prompt if omitted)")
    ap.add_argument("--fill", choices=["imm", "nop"], default="imm",
                    help="imm: rewrite immediate; nop: replace instruction with NOPs")
    ap.add_argument("--src", default=None, help="原文件路径（等价于位置参数 exe）")
    ap.add_argument("--out", default=None, help="输出 exe 路径")
    args = ap.parse_args()

    interactive = args.target is None
    target = args.target
    if interactive:
        target = choose_target_console()
        if target is None:
            print("已取消。")
            return 0

    targets = ["player", "ai"] if target == "both" else [target]
    print_gravity_reference(targets)

    value = args.value
    if interactive:
        value = ask_value_console(0.0 if value is None else value)
        if value is None:
            print("已取消。")
            return 0
    if value is None:
        value = 0.0

    # 解析原文件路径：位置参数 > --src > 自动探测 > 交互输入
    given = args.exe or args.src
    if given:
        src = resolve_user_path(given)
        if not src:
            print(f"错误: 找不到指定的文件: {given}")
            print("已尝试: 当前目录、脚本所在目录")
            if not interactive:
                return 1
            src = ask_source_console()
            if not src:
                print("已取消。")
                return 0
    else:
        src = autodetect_exe()
        if src:
            print(f"自动找到: {src}")
        elif interactive:
            src = ask_source_console()
            if not src:
                print("已取消。")
                return 0
        else:
            print("错误: 未指定有效的 jointops.exe 路径。")
            print("用法: python patch_gravity.py jointops.exe")
            return 1

    out = args.out
    if out is None:
        src_dir = os.path.dirname(os.path.abspath(src))
        out = os.path.join(src_dir, f"jointops_patched_{target}_g{value:g}.exe")
    if os.path.abspath(out) == os.path.abspath(src):
        print("错误: 输出路径不能与原文件相同，请换一个文件名。")
        return 1

    try:
        result = run_patch(src, target, value, args.fill, out)
    except Exception as e:
        print(f"\n[补丁失败] {e}")
        return 1

    names = {"player": "玩家", "ai": "AI", "both": "玩家 + AI"}
    if result is None:
        print("\n[完成] 当前文件已经是目标重力值，无需修改。")
    else:
        print(
            f"\n[完成] 已生成补丁（{names.get(target, target)}），重力值 {value:g}：\n{result}\n\n"
            "原 jointops.exe 未被修改；输出是源目录下的新文件。\n"
            "确认无误后，可自行用它替换原文件（建议先备份）。"
        )
    if interactive:
        ask("\n按回车退出...")
    return 0


if __name__ == "__main__":
    sys.exit(main())
