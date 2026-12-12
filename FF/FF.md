# DFBHD 玩家与 AI 的子弹 / 爆炸伤害结算

作者：**Ling**（Copyright (C) 2026 Ling）

适用游戏：Delta Force: Black Hawk Down **1.5.0.5**（Steam / Team Sabre，含 `/mod Ling`）
适用对象：玩家与 AI（bot）的子弹、爆炸伤害结算

## 文件

| 文件 | 作用 |
|---|---|
| `dinput8.dll` | ASI Loader：转发 `DirectInput8Create`，启动后扫描并加载游戏目录的 `*.asi` |
| `bhd_pen.asi` | 伤害结算补丁本体，加载后约 15 秒生效 |

## 修改后的结算规则

### 子弹（玩家与 AI 通用）

- 命中**友军载具**：车体出现进弹/出弹两处效果；对载具 **0 伤害**；子弹沿原路径**继续飞行**；
- 穿过友军载具后命中**敌人**：伤害与没有遮挡时一致；
- 命中敌人载具/敌人：正常结算。

### 爆炸

- **士兵**（玩家或 AI）投出的爆炸物（榴弹、火箭、40mm 等）：
  对**同阵营**目标 **0 伤害**（友军爆炸不再炸伤队友）；
- **载具爆炸**（友军载具被摧毁时的爆炸）：
  仍然会伤害附近的友军（不会被误免）；
- **自己炸自己**：正常掉血（自伤保留）；
- 对**敌人**：正常伤害。

## 安装

1. 关闭游戏；
2. 把 `dinput8.dll` 和 `bhd_pen.asi` 复制到游戏目录（`dfbhd.exe` 所在目录）；
3. 正常启动游戏，约 15 秒后自动生效。

如果游戏目录已经有别的 `dinput8.dll`，先备份再覆盖。

## 卸载

删除游戏目录里的 `dinput8.dll` 和 `bhd_pen.asi` 即可恢复原版。

## 日志

- `%TEMP%\bhd_asi.log`：ASI 加载记录，应出现 `load bhd_pen.asi -> ...`
- `%TEMP%\bhd_pen.log`：补丁记录，应出现：
  - `patched 0x49098B: 74 07 -> 90 90`
  - `killzone same-team immunity hook installed`
  - `patched 0x492FCF same-team killzone skip`

## 原理（地址仅对 1.5.0.5 这份 dfbhd.exe）

- `0x49098B`：`je` 改成 NOP，让玩家同阵营普通子弹走“返回 0、子弹继续”的路径；
- `0x492DB5`：killzone 单体伤害 `0x492D80` 的 inline hook，仅当攻击者是有机体（item type == 3）且同阵营时跳过；
- `0x492FCF`：killzone 处理器 `0x492F70` 的 code cave，同样只跳过“有机体 owner + 同阵营”。

## 注意

- 只修改进程内存，不修改 `dfbhd.exe` 文件。
- 仅适用于 `dfbhd.exe` SHA-256
  `820DF781D1AFF879F649A71B14658E06A1A1CEFF714FC9DE5D24EA606A43284D`（1.5.0.5）。
- 仅供单机/合作使用；联机使用可能被判定作弊。
- 如果游戏无法启动，删除这两个文件即可恢复原版。
- 游戏目录里的其他 `*.asi` 也会被 `dinput8.dll` 一起加载。
