# BHD Binocular Function Map

## Key globals

| Address | Meaning |
|---|---|
| 0x0096C4B0 | Binocular active flag (synced from B1 every frame) |
| 0x0096C4B1 | B-key toggle flag |
| 0x0096C4B4 | Random offset X (yaw) |
| 0x0096C4B8 | Random offset Y (pitch) |
| 0x009FB418 | Latch: randomize only once per raise |

## Offset generation and application (concrete method)

### Generate: FUN_00489860 (0x00489860)

```c
r = FUN_0055E780();                  // 16-bit random value
FUN_0055E6E0(r << 16, &x, &y);       // 32-bit angle -> (sin, cos) * 2^22
DAT_0096C4B4 = x * 8;                // yaw offset
DAT_0096C4B8 = y * 8;                // pitch offset
```

```asm
00489866  CALL 0x0055E780
00489872  SHL  EAX,0x10
00489877  CALL 0x0055E6E0
00489882  LEA  ECX,[EAX*0x8]
00489889  LEA  EAX,[EDX*0x8]
00489893  MOV  [0x0096C4B4],ECX
00489899  MOV  [0x0096C4B8],EAX
```

### Trig lookup: FUN_0055E6E0 (0x0055E6E0)

```c
i = angle >> 22;                     // 0..1023
f = angle & 0x3FFFFF;                // fractional part
sin = lerp(sinTab[i], sinTab[i+1], f);
cos = lerp(sinTab[i+256], sinTab[i+257], f);  // 0x00654CF4 -> 0x00E924E8
```

- The sin table is at `0x00E920E8` and is built by `FUN_0055E350` as `sin(i*2*pi/1024) * 4194304` (constant `0x006115A8`).
- Table step constant `0x006121E8` = 2*pi/1024.

### Apply: camera FUN_004B7110 (0x004B7110)

```c
if (DAT_0096C4B0) {
    if (DAT_009FB418 == 0) {         // first frame after raising
        DAT_009FB418 = 1;
        FUN_00489860();
    }
    camYaw   += DAT_0096C4B4;        // 0x004B738A
    camPitch += DAT_0096C4B8;        // 0x004B739A
    fov = 0x140000;                  // 20.0 deg (16.16)
} else {
    DAT_009FB418 = 0;                // 0x004B7412
}
```

### Apply: aim ray FUN_0047CA90 (0x0047CA90)

```c
yawOff   = DAT_0096C4B0 ? DAT_0096C4B4 : 0;
pitchOff = DAT_0096C4B0 ? DAT_0096C4B8 : -weapon[+0x08];
aim = FUN_004808D0(player, 0x3E80000, yawOff, pitchOff);  // 0x0047D432
```

### Apply: render camera FUN_005361B0 (0x005361B0)

```c
copy 6-int camera struct;
if (DAT_0096C4B0) {
    cam[3] += DAT_0096C4B4;          // 0x00536229 / 0x00536231
    cam[4] += DAT_0096C4B8;          // 0x00536239 / 0x0053623F
}
fov = DAT_0096C4B0 ? 0x140000 : default;  // 0x00536212
```

### Magnitude

- Angle unit: full circle = 2^32; the double at `0x00611420` = 683565275.6 = 2^32/(2*pi).
- Offset radius = 8 * 2^22 / 2^32 * 360 deg = **2.8125 deg**, random direction.
- Generated once per raise (`0x009FB418` latch), cleared when lowered, re-randomized on the next raise.

## Functions and blocks

| Function | Address | Key block | Purpose |
|---|---|---|---|
| B key item | 0x006299A0 | id=0x23, command `binoculars` | Binocular key binding |
| FUN_00489CC0 | 0x00489CC0 | case 0x23: 0x00489DFE / 0x00489E0C | Toggles DAT_0096C4B1 |
| FUN_004240C0 | 0x004240C0 | 0x0042413A / 0x0042416B | Per-frame B0=B1; forced off on death/vehicle |
| FUN_004B7110 | 0x004B7110 | 0x004B7372 latch, 0x004B7385 generate, 0x004B738A / 0x004B739A add offsets, 0x004B7412 clear latch | Camera update; binocular FOV=0x140000 (20 deg) |
| FUN_00489860 | 0x00489860 | 0x00489866, 0x00489877, 0x00489893 / 0x00489899 | Generates random offsets into B4/B8 |
| FUN_0055E780 | 0x0055E780 | whole function | 16-bit PRNG |
| FUN_0055E6E0 | 0x0055E6E0 | whole function | 32-bit angle -> (sin, cos) x 2^22 |
| FUN_0055E350 | 0x0055E350 | 0x0055E35C-0x0055E37C | Builds sin table at 0x00E920E8, scale 4194304, step 2*pi/1024 |
| Character gravity & movement update_upfx | 0x0047CA90 | 0x0047D41A / 0x0047D41F read B4/B8, 0x0047D432 call FUN_004808D0 | Adds offsets to the aim ray |
| FUN_004808D0 | 0x004808D0 | whole function | Builds aim vector with yaw/pitch offset |
| FUN_005361B0 | 0x005361B0 | 0x0053620E-0x00536212 FOV, 0x00536229-0x00536241 add offsets | Renders the camera (also used by screenshot path) |
| FUN_0052B050 | 0x0052B050 | whole function | Draws `Binoculr.tga` full-screen |
| FUN_00489CC0 gates | 0x00489CC0 | 0x00489F54 (0x95 fire), 0x0048A01B (0x96 alt fire), 0x0048A59B (0xD1 weapon switch), 0x0048A5C5 (0xD2 reload), 0x0048A864 (0xD3 zoom) | Returns 1 while binoculars are active |
| FUN_00504230 | 0x00504230 | `HUDBINOCSRANGEXY` (0x0064BB34) branch | HUD range readout position config |
| Texture resource | 0x0064F718 | `Binoculr.tga` | Binocular overlay texture name |
