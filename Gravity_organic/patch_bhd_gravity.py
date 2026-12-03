# -*- coding: utf-8 -*-
"""
BHD (Delta Force: Black Hawk Down) 人物重力补丁
目标文件: DFBHD.exe (PE32)

用法（任选其一）:
    1) python patch_bhd_gravity.py DFBHD.exe
    2) python patch_bhd_gravity.py "D:\\...\\DFBHD.exe"
    3) 把 DFBHD.exe 直接拖到本脚本上
    4) python patch_bhd_gravity.py
    5) python patch_bhd_gravity.py DFBHD.exe --target player --value -0.001

说明:
    - 不硬编码任何安装路径，脚本可随意分发。
    - 只读取原文件；补丁输出到源 exe 所在目录，文件名带 _patched，不覆盖原文件。
    - 交互模式先选对象（玩家 upfx / AI org2），显示原游戏重力值，再输入自定义值。
    - 先按已知 VA 校验；偏移不符时，用 11 字节上下文签名在可执行段中唯一定位。
"""
import argparse
import os
import struct
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
EXE_NAME = "DFBHD.exe"

# 两处指令都是 81 <modrm> 74 <imm32>，共 7 字节；imm32 位于 +3
INSN_LEN = 7
IMM_OFF = 3

PATCH_SITES = {
    "player": {
        "label": "玩家/人类 (upfx)",
        "va": 0x0047EBB3,
        # f7 c1 00 00 42 00   test ecx, 0x420000
        # 75 07               jne +7
        # 81 43 74            add dword [ebx+0x74], imm32
        "sig": bytes.fromhex("f7 c1 00 00 42 00 75 07 81 43 74"),
        "sig_delta": 8,
        "gravity": -0xD0,
        "desc": "upfx human gravity (0x47CA90)",
    },
    "ai": {
        "label": "AI 有机体 (org2)",
        "va": 0x0047C488,
        # f7 46 20 00 00 42 00   test dword [esi+0x20], 0x420000
        # 75 07                  jne +7
        # 81 46 74               add dword [esi+0x74], imm32
        "sig": bytes.fromhex("f7 46 20 00 00 42 00 75 07 81 46 74"),
        "sig_delta": 9,
        "gravity": -0xD00,
        "desc": "org2 AI gravity (0x477350)",
    },
}


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def parse_pe(data):
    """解析 PE32，返回 (image_base, sections)。仅用标准库。"""
    if data[:2] != b"MZ":
        raise ValueError("不是有效的 MZ/PE 文件")
    e = u32(data, 0x3C)
    if data[e:e + 4] != b"PE\x00\x00":
        raise ValueError("不是有效的 PE 文件")
    coff = e + 4
    nsec = u16(data, coff + 2)
    opt_size = u16(data, coff + 16)
    opt = coff + 20
    if u16(data, opt) != 0x10B:
        raise ValueError("仅支持 PE32 (32-bit)")
    image_base = u32(data, opt + 28)
    secs = []
    st = opt + opt_size
    for i in range(nsec):
        o = st + i * 40
        secs.append({
            "name": data[o:o + 8].rstrip(b"\x00").decode("latin1", "replace"),
            "vsize": u32(data, o + 8),
            "vaddr": u32(data, o + 12),
            "rawsize": u32(data, o + 16),
            "rawptr": u32(data, o + 20),
            "chars": u32(data, o + 36),
        })
    return image_base, secs


def va_to_off(va, image_base, secs):
    rva = va - image_base
    for s in secs:
        size = max(s["vsize"], s["rawsize"])
        if s["vaddr"] <= rva < s["vaddr"] + size:
            delta = rva - s["vaddr"]
            if delta >= s["rawsize"]:
                return None
            return s["rawptr"] + delta
    return None


def locate_site(data, key, image_base, secs):
    """先按 VA，失败后用唯一上下文签名定位。返回 (文件偏移, 方式)。"""
    site = PATCH_SITES[key]
    off = va_to_off(site["va"], image_base, secs)
    if off is not None:
        head = data[off:off + 3]
        if head == site["sig"][-3:]:
            return off, "VA"

    hits = []
    for s in secs:
        if not (s["chars"] & 0x20000000):
            continue
        blob = data[s["rawptr"]:s["rawptr"] + s["rawsize"]]
        i = 0
        while True:
            j = blob.find(site["sig"], i)
            if j < 0:
                break
            off = s["rawptr"] + j + site["sig_delta"]
            if data[off:off + 3] == site["sig"][-3:]:
                hits.append(off)
            i = j + 1
    if len(hits) == 1:
        return hits[0], "signature"
    if not hits:
        raise ValueError("未找到签名，可能是未知版本")
    raise ValueError(f"签名命中 {len(hits)} 处，已中止以免打错位置")


def fixed32(value):
    """把 16.16 浮点值转成 32 位定点（四舍五入）。"""
    x = int(round(value * 65536.0))
    if x < -0x80000000 or x > 0x7FFFFFFF:
        raise ValueError("数值超出 16.16 可表示范围")
    return x & 0xFFFFFFFF


def run_patch(src, target, value, out):
    data = bytearray(open(src, "rb").read())
    image_base, secs = parse_pe(data)
    keys = ["player", "ai"] if target == "both" else [target]
    imm = fixed32(value)
    new_signed = imm if imm < 0x80000000 else imm - 0x100000000

    print(f"\n目标重力值: {value:g}  (16.16: {new_signed} = 0x{imm:08X})")
    changed = 0
    for k in keys:
        site = PATCH_SITES[k]
        off, how = locate_site(data, k, image_base, secs)
        cur = struct.unpack_from("<i", data, off + IMM_OFF)[0]
        print(f"[{site['label']}] VA={site['va']:#010x} file_off={off:#x} ({how})")
        print(f"  当前值: {cur} ({cur / 65536.0:.6f})  ->  {new_signed} ({new_signed / 65536.0:.6f})")
        if cur == new_signed:
            print("  已经是目标值，跳过")
            continue
        struct.pack_into("<I", data, off + IMM_OFF, imm)
        changed += 1

    if changed == 0:
        print("\n没有需要修改的指令（可能已打过同样的补丁）。")
        return None
    with open(out, "wb") as f:
        f.write(data)
    return out


def fmt_gravity(v):
    return f"{v:#x} ({v}) ≈ {v / 65536.0:.6f}"


def print_reference(keys):
    print("\n参考：原游戏重力值（16.16 定点，单位/帧²）")
    labels = {"player": "玩家/人类 (upfx)", "ai": "AI (org2)       "}
    for k in keys:
        print(f"  {labels[k]}: {fmt_gravity(PATCH_SITES[k]['gravity'])}")
    if len(keys) > 1:
        print("  （两者会使用同一个新数值）")


def ask(prompt):
    try:
        return input(prompt)
    except EOFError:
        return None


def choose_target_console():
    print("=" * 52)
    print(" BHD 人物重力补丁")
    print("=" * 52)
    print("请选择要修改重力的对象：")
    print("  1) 玩家/人类 (upfx)")
    print("  2) AI 有机体 (org2)")
    print("  3) 两者（玩家 + AI）")
    print("  0) 取消")
    while True:
        s = ask("输入 1/2/3/0: ")
        if s is None:
            return None
        s = s.strip()
        if s == "1":
            return "player"
        if s == "2":
            return "ai"
        if s == "3":
            return "both"
        if s == "0":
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


def resolve_user_path(p):
    p = p.strip().strip('"').strip("'")
    if not p:
        return None
    if os.path.isabs(p):
        return os.path.abspath(p) if os.path.isfile(p) else None
    for base in (os.getcwd(), SCRIPT_DIR):
        cand = os.path.abspath(os.path.join(base, p))
        if os.path.isfile(cand):
            return cand
    return None


def autodetect_exe():
    for base in (SCRIPT_DIR, os.getcwd()):
        p = os.path.join(base, EXE_NAME)
        if os.path.isfile(p):
            return os.path.abspath(p)
    return None


def ask_source_console():
    print("未自动找到 DFBHD.exe。")
    while True:
        s = ask("请输入文件名或完整路径（可把文件拖进此窗口；回车取消）: ")
        if s is None or not s.strip():
            return None
        p = resolve_user_path(s)
        if p:
            return p
        print("文件不存在，请重试。")


def main():
    ap = argparse.ArgumentParser(description="BHD character gravity patch")
    ap.add_argument("exe", nargs="?", help="DFBHD.exe path")
    ap.add_argument("--src", help="same as positional exe")
    ap.add_argument("--target", choices=["player", "ai", "both"], help="skip the interactive menu")
    ap.add_argument("--value", type=float, default=None,
                    help="gravity in 16.16 units/tick^2 (interactive prompt if omitted)")
    ap.add_argument("--out", help="output path")
    args = ap.parse_args()

    interactive = args.target is None

    target = args.target
    if interactive:
        target = choose_target_console()
        if target is None:
            print("已取消。")
            return 0

    keys = ["player", "ai"] if target == "both" else [target]
    print_reference(keys)

    value = args.value
    if interactive:
        value = ask_value_console(0.0 if value is None else value)
        if value is None:
            print("已取消。")
            return 0
    if value is None:
        value = 0.0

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
            print("错误: 未指定有效的 DFBHD.exe 路径。")
            print("用法: python patch_bhd_gravity.py DFBHD.exe")
            return 1

    out = args.out
    if out is None:
        src_dir = os.path.dirname(os.path.abspath(src))
        out = os.path.join(src_dir, f"DFBHD_patched_{target}_g{value:g}.exe")
    if os.path.abspath(out) == os.path.abspath(src):
        print("错误: 输出路径不能与原文件相同，请换一个文件名。")
        return 1

    try:
        result = run_patch(src, target, value, out)
    except Exception as e:
        print(f"\n[补丁失败] {e}")
        return 1

    names = {"player": "玩家/人类", "ai": "AI", "both": "玩家 + AI"}
    if result is None:
        print("\n[完成] 当前文件已经是目标重力值，无需修改。")
    else:
        print(
            f"\n[完成] 已生成补丁（{names.get(target, target)}），重力值 {value:g}：\n{result}\n\n"
            "原 DFBHD.exe 未被修改；输出是源目录下的新文件。\n"
            "确认无误后，可自行用它替换原文件（建议先备份）。"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
