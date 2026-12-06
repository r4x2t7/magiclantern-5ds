# Magic Lantern · 佳能 EOS 5Ds 移植（固件 1.1.4）

[English](README.en.md) | **简体中文** | [Русский](README.ru.md)

这是 **佳能 EOS 5Ds**（双 DIGIC 6，固件 1.1.4）的 Magic Lantern 移植版。
本仓库 fork 自 [`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)，
包含 5Ds 的机型目录 `platform/5DS.114`，以及让 ML 在这台机器上跑起来所需的
引导、GUI 和显示修复。

> **当前状态（2026-12-06）：相机能带着 ML 正常开机，ML 全程存活，ML 自己的菜单能呼出、能操作、能关闭。**
> 24 个功能模块的 init 全部完成，属性系统注册并正常工作，ML 任务在跑；
> 机身拍照、回放、按键全部和原厂固件一样。完整的绘制通路——indexed 缓冲 →
> 带 alpha 的 `indexed2rgb()` → Canon 的 960×540 RGBA 图层——已在真机上跑通，
> 像素直接压在 Canon 实时界面上，**全程没有调用 `XimrExe`**。
> 字体（RBF）加载和 `bmp_printf` 文字输出也已打通。
> **MENU 仍然是 Canon 的菜单**：ML 不抢这个键，ML 自己的菜单改用删除键打开
> （打开条件与官方 ML 相同：只在 Canon 的 GUI 空闲时），菜单打开时才能被 ML 认领，
> 不认领的键原样交给 Canon，所以快门和拨轮行为不变。菜单开着时按 MENU 或
> 半按快门就退出，两个界面不会同时出现。

![ML 第一个可交互菜单在 5Ds 背屏上](screenshots/5ds-menu-first-working-2026-12-06.jpg)

*2026-12-06，step 63。第一个真正可交互的 ML 菜单，整屏铺满背屏：标题行
`ML 5DS` / `firmware 1.1.4` / `bring-up port`，四项 `Overlay / Zebra /
Display test / Key codes` 及右侧数值，当前项左侧 2px 黄色标记、整行高亮，
下面一行随选项变化的说明，底部 `SET next   INFO toggle   Q close` 与右下角
`last key 0x4`（最后一次按键的原始键码）。这张是 step 63 的版本，当时还用 MENU
呼出；从 step 64 起按官方 ML 的做法改到删除键，MENU 归还给 Canon。*

下面这张是 step 40 的 HUD 与只读面板，用来证明绘制通路本身：

![Magic Lantern 在 5Ds 背屏上绘制 HUD 与面板](screenshots/5ds-hud-panel-2026-12-06.jpg)

*2026-12-06，step 40。左上角一行 HUD（`ISO 100 F2.8 1/250`，右对齐，下压一条
1px 细线）和左下角一块 300×150 的深灰面板（标题 `ML 5DS`、两行参数、左侧 2px
黄色选中标记、底部 `Q CLOSE`），全部由 ML 自己的绘制通路画在 Canon 实时界面上。
文字来自卡上的 RBF 字体，说明字体加载、字宽表、字形渲染都是通的。
用本仓库的 `autoexec.bin` 在机身上实拍。*

早期那条更简单的双色验证条（只证明 RGB 通路，不含文字）：
![RGB 通路验证条](screenshots/5ds-rgb-path-2026-12-06.jpg)

完整的证据、地址出处和二分记录：**[`platform/5DS.114/PORTING-NOTES.md`](platform/5DS.114/PORTING-NOTES.md)**

---

## 现在能做什么 / 还不能做什么

| | |
|---|---|
| 卡上放 `autoexec.bin` 就能开机 | 可以 |
| 24 个功能 init（`module`、`fio-ml`、`exmem`、`lens`、`property` …） | 全部通过 |
| Canon 属性通知（PropMgr 回调） | 正常，实测持续 60 秒以上 |
| ML 任务 `console`、`module`、`debug`、`redraw` | 正常创建运行 |
| **ML 绘制：indexed → RGBA → 屏幕** | **已在真机验证** |
| **卡上 RBF 字体加载 + `bmp_printf` 文字** | **已在真机验证** |
| **HUD + 面板布局（第一步 UI）** | **已在真机验证** |
| 拍照、回放、机身按键 | 正常 |
| 卡上日志（根目录 `B2.TXT`） | 有，限速 250ms 一次 |
| **ML 菜单：SET 移动 / INFO 切换 / Q 关闭** | **已在真机验证（step 63）** |
| **删除键呼出 ML 菜单**（与官方 ML 相同） | 已实现，真机确认中 |
| **Canon 自己的菜单（MENU 键）** | **ML 不再占用** |
| 斑马纹、峰值对焦等诊断功能 | 还没有 |
| 大分区 / exFAT | 还没有 |

## 四个故障，四个根因

1. **开机 Err 70** —— `platform_post_init()` 用自己写的 CPU 自旋
   （`boot_busy_ms`）去等 GUI 图层。这台机器在开机头几毫秒读到的指针必然是
   NULL，于是三段循环把预算全跑满，**约 4 秒纯 CPU 空转**压在 Canon 的初始化
   窗口里，Canon 的看门狗一到点就报 Err 70。现在等待整段去掉，只在需要测试
   睡眠本身时保留一次 `msleep(100)`。
2. **黑屏** —— `src/zebra.c` 的 `PROP_LV_OUTPUT_TYPE` handler 调了 `redraw()`，
   也就是往 Canon 的 GUI 队列里注入假按键，走 `gui_main_struct` /
   `gui_task_list`。这两个都是 5D4 的地址，在本机 32MB ROM 里**一次都没出现过**，
   所以第一条 LV 输出属性到达时，Canon 的 PropMgr 就被写死，而整块背屏的刷新
   都依赖 PropMgr。注入目前关闭，等事件码和队列都在运行期验证过再开。
3. **Err 70 的第二种形态** —— `module_load_task()` 开机就去查文件大小、
   建文件写入关闭、扫目录，全走 ML 自己的 FIO 钩子，全在 Canon 启动窗口内。
   **这个移植的硬规矩：Canon 启动期间不做任何 SD 卡 I/O。** 模块扫描现在推迟 20 秒。
4. **菜单呼不出来** —— 从第一次能显示面板到菜单真正响应 MENU，中间隔了十几版，
   因为**三个哑弹叠在一起**，每一个都让前一个查不出来：任务替换表登记好了，
   但 `task_dispatch_hook` 的安装语句被注释掉了；装上之后，钩子自己的前置门
   `context->pc == task_trampoline` 比的又是 5D4 的占位地址，永不成立；而用来
   定位的证据（`T saw`）被 `property.c` 每秒几十行的追踪刷穿了 16KB 环形缓冲，
   一个都不剩。反汇编 Canon 调度器 `0xFEE9E082` 把地址和结构体布局一起钉死：
   `ldr r3,[0x46EC]; cbz r3; … blx r3` 证明钩子默认 NULL、参数就是
   `(context, prev, next)`，紧跟的 `add.w r0,r4,#0x50` 证明 `->context` 在
   `next+0x50`，正好是 `CONFIG_TASK_STRUCT_V2`。菜单出来之后**还有第四个坑**：
   它只显示右下角，因为图层是 960×540 但**背屏只显示其中 720×480 的一个窗口**
   （偏移 (120,30)，就是 `BMP_W_MINUS/BMP_H_MINUS`），代码却按 960 排版，
   文字全落在可见区左侧外面 —— 见 `PORTING-NOTES.md` 3.7。

## 在真机上验证过的地址

| 符号 | 地址 | 依据 |
|---|---|---|
| `gui_main_struct` | `0x4B80` | GUI 主任务 `0xFE12B1F0` 用 `[r4+0x30]` 当 msg_queue、`[r4+0x0C]` 当 counter；`GUI_Initialize 0xFE12B2AC` 把 `msg_queue_create("GuiMainQueue",0x400)` 存进 `+0x30` |
| `GUI_Control` | `0xFE12B396` | 打印 `"GUI_Control(...)"` 后 tail-call `0xFE12B188`（事件环形缓冲 `0x1C7F0`，post `[gui_main_struct+0x30]`） |
| `_rgb_vram_info` | `0xDB5C` | 基址 `0xDB54` 在 ROM 里出现 8 次，全在屏幕模块内；运行期读出 MARV，960×540 |

t ≈ 25 秒的运行期探测：`rgb_ptr 0x034C6100`、签名 `"MARV"`、
`bitmap_data 0x032CBD00`、960×540，且 `0x034C6100 - 0x032CBD00 = 960*540*4`，
说明该图层是一张 960×540 的 RGBA8888 平面。往里面直接刷两块原始像素，
背屏上就能看到，而且其中较窄的那块正好是被 `x = 120` 裁掉的部分——证明
`BMP_W_MINUS -120` / `BMP_H_MINUS -30` 这组裁剪参数正确，**而且刷新 OSD
根本不需要 `XimrExe`**。

> 这条证据其实从一开始就摆在眼前（`UI-DESIGN.md` 第 11 行也写着"可见区 720×480，
> 位于 960×540 图层的 (120,30)"），但菜单排版仍然按 960 写，于是 step 62 的菜单
> 只露出右下角。发现方式很土也很有效：把背屏照片裁成 810×540，1 个 bmp 单位
> 刚好 1.125 像素，逐行算位置和实测一对，六行全中。

**这两处不要调用**（5D4 遗留、本机 ROM 中零次出现）：`gui_task_list 0xFCFC`、
`XIMR_CONTEXT 0x4d1fc`、`XimrExe 0xFE1FD630`、`dialog_redraw 0xFE4C4C30`。

## 编译

Windows 上需要 ARM 工具链 + msys2：

```
export PATH="/c/Users/jw/arm-toolchain/shim:/c/msys64/usr/bin:$PATH"
cd platform/5DS.114
make ARM_BINPATH=/c/Users/jw/arm-toolchain/bin build/autoexec.bin
```

产物复制到卡根目录，改名 `autoexec.bin`。务必校验全文 XOR 为 0：

```
python -c "d=open('build/autoexec.bin','rb').read();x=0
for b in d: x^=b
print(len(d), hex(x))"
```

**卡上还需要 `ML/` 目录**，而且 `ML/FONTS/` 不能是空的。这台机器的字体不是从
ROM 读的（`CONFIG_NO_BFNT`），而是开机后从卡上加载的 RBF 文件；`ML/FONTS/` 空着
时 `_load_fonts()` 会静默失败，所有动态字体 bitmap 都是 NULL，结果是**能画纯色
方块、但一个字都显示不出来**。把仓库里的字体拷过去即可：

```
mkdir -p /path/to/card/ML/FONTS
cp data/fonts/*.rbf /path/to/card/ML/FONTS/
```

所有移植开关都在 `platform/5DS.114/features.h` 里，每个开关上方都写了当前取值
的证据；汇总表在 `PORTING-NOTES.md`。

## 卡上调试

程序在内存里维护一份启动日志，`_mem_init` 之后就开始往卡根目录的 `B2.TXT`
落盘，最快 250ms 一次。标记含义：`07ok` / `07skip`（功能 init 结果）、
`0TC` / `0TR`（`task_create`）、`0MM`（模块加载推迟）、`0P` / `0Q`（属性通知与
handler 追踪）、`0H alive`（心跳）、`P4` / `P5` / `P6`（显示探测与绘制测试）。

注意这版的 `FIO_CreateFile()` 不会截断同名文件，而是再加一条目录项，所以
写日志前会先循环删除同名文件。

## 相关链接

* 上游：[`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)
* Magic Lantern 官网：<https://www.magiclantern.fm/>
* 上游原始 README 保留为 [`README.upstream.md`](README.upstream.md)

## 许可

GPL，与 Magic Lantern 一致。ML 不是破解固件，它是**和 Canon 自己的软件并行运行
的独立程序**，从卡上加载，唯一的改动是让相机能够运行卡上的程序。
