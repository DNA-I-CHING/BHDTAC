# Delta Force: Black Hawk Down — 武器瞄准 flags 分析

> **目标**：`DFBHD.exe`（PE32 / x86，ImageBase `0x00400000`，MD5 `d6f51ad03ca62f040586b8b5e3ca8181`）
> **方法**：Ghidra 静态反编译 + 原始文件字节校验 + Unicorn 函数级模拟
> **声明**：仅供学习、研究与单人 MOD 使用，勿用于联机作弊或商业用途。

---

## 1. 摘要

武器定义的 flags 位于 `+0x28`：

| 位 | 名称 | 字符串地址 |
|---|---|---|
| bit0 | `Scoped` | `0x00642998` |
| bit1 | `Sighted` | `0x00642990` |

瞄准有效性由 `FUN_0052ce00` 判定。它只在**移动时**额外要求 `Sighted`：移动且 `Sighted` 为 0 就直接返回 0。因此 Scoped 武器移动时无法开镜；Sighted 武器可以。

缩放倍率来自 `def+0x34`（`scope_max_mag`，最小 2），由 `FUN_00488260` 读取，与上述瞄准门控相互独立。

---

## 2. 关键地址

| 项 | 地址 / 偏移 |
|---|---|
| 瞄准判定 | `FUN_0052ce00` |
| Scoped 访问器 | `FUN_00488d90` → `def+0x28 & 1` |
| Sighted 访问器 | `FUN_00488dc0` → `def+0x28 & 2` |
| 换弹判定 | `FUN_00488df0` → `weapon+0x2C == 4` |
| 移动位 | `entity+0x100 & 0x180000` |
| 缩放倍率 | `def+0x34`，写入 `weapon+0x10`，最小 2 |
| 补丁点 | VA `0x0052CE6A`：`74 12` → `90 90` |

指针链：`DAT_0096c290`（玩家实体）`+0xDC` → 武器对象 `+0x38` → 武器定义。两个访问器还要求瞄准状态 `DAT_0096c3e0` 非 0。

---

## 3. 判定流程

`FUN_0052ce00` 反编译整理：

```c
uVar2 = 1;
if (!player || !weapon || !def) return 0;
if (FUN_00488df0()) return 0;                       // 换弹
if (!(player->flags20 & 0x2004) && (DAT_009f2128 || !DAT_007f2dd0)) {
    if (player->flags100 & 0x180000) {              // 移动
        if (!FUN_00488dc0()) goto fail;             // 移动且非 Sighted → 失败
    }
    if (FUN_00488d90()) goto ok;                    // Scoped 且正在瞄准
    if (FUN_00488dc0()) goto ok;                    // Sighted 且正在瞄准
}
fail: uVar2 = 0;
ok:
    if (!FUN_00488dc0() && (player->flags20 & 0x20000) &&
        player->zoom < DAT_00b63374 - 0x7333) uVar2 = 0;
return uVar2;
```

即：移动门控只认 `Sighted`，Scoped 在移动分支上被直接判失败。

---

## 4. 补丁

`0x0052CE6A` 是失败分支的 `JZ +0x12`：

```
0x0052CE63  E8 58 BF F5 FF     call FUN_00488dc0   ; Sighted
0x0052CE68  85 C0              test eax,eax
0x0052CE6A  74 12              jz   0x0052CE7E     ; ← 补丁点
0x0052CE6C  E8 1F BF F5 FF     call FUN_00488d90   ; Scoped
```

改成 `90 90` 后，移动时不再因“非 Sighted”直接失败，后续仍走 Scoped / Sighted 判断：

| 场景 | 原版 | 补丁后 |
|---|---|---|
| Scoped 移动 | 0 | **1** |
| Scoped 静止 | 1 | 1 |
| Sighted 移动 | 1 | 1 |
| 无 sights 移动 | 0 | 0 |
| 换弹 | 0 | 0 |
| 未持镜 | 0 | 0 |

只删除了“移动限制”，缩放、换弹、状态机等其余逻辑不变。

文件层面（本版本 `.text` 的 RVA 与文件偏移一致）：

```
文件偏移 0x12CE6A：74 12 → 90 90
上下文：85 C0 [74 12] E8 1F BF F5 FF
```

---

## 5. 验证

Unicorn 函数级模拟（`FUN_0052ce00` 原版）：

```
aim scoped stationary: 1 PASS
aim scoped moving:     0 PASS
aim sighted moving:    1 PASS
aim no sight:          0 PASS
```

在模拟代码中写入 `74 12 → 90 90` 后：

```
scoped moving (patched):      1 PASS
scoped moving not aiming:     0 PASS
scoped moving reloading:      0 PASS
sighted moving unchanged:     1 PASS
no sight moving unchanged:    0 PASS
no sight stationary unchanged: 0 PASS
RESULT: PASS
```

---

## 6. 插件

`BHD_Sight.asi`：加载时按 RVA `0x12CE6A` 校验目标字节，匹配则写入 `90 90`；不匹配则回退到唯一签名扫描，仍失败则只写日志、不改内存。

- 加载器：`dinput8.dll` 代理，扫描 `<游戏目录>\scripts\*.asi`
- 配置：`BHD_Sight.ini` → `[Options] ScopedMoveAim=1`（0 = 关闭）
- 日志：`scripts\BHD_Sight.log`、`dinput8_proxy.log`

安装：`bin\dinput8.dll` 放游戏根目录，`bin\scripts` 整个放游戏根目录。

---

## 7. 地址速查

| 名称 | 地址 | 说明 |
|---|---|---|
| 瞄准判定 | `0x0052CE00` | 返回 1 可瞄准 |
| Scoped 访问器 | `0x00488D90` | `def+0x28 & 1` |
| Sighted 访问器 | `0x00488DC0` | `def+0x28 & 2` |
| 换弹判定 | `0x00488DF0` | `weapon+0x2C == 4` |
| 缩放倍率 | `0x00488260` | 读 `def+0x34`，最小 2 |
| 补丁点 | `0x0052CE6A` | `74 12` → `90 90` |
| 武器定义 flags | `def+0x28` | bit0 Scoped / bit1 Sighted |
