# Magic Lantern · 佳能 EOS 5Ds 移植（固件 1.1.4）

[English](README.en.md) | **简体中文** | [Русский](README.ru.md)

这是 **佳能 EOS 5Ds**（双 DIGIC 6，固件 1.1.4）的 Magic Lantern 移植版。
本仓库 fork 自 [`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)，
包含 5Ds 的机型目录 `platform/5DS.114`，以及让 ML 在这台机器上跑起来所需的
引导、GUI 和显示修复。

> **当前状态（2026-12-09，step 124）：斑马纹与对焦峰值同时可用。**
> 绿色是对焦峰值（合焦边缘），红色斜线是过曝斑马纹，中央 `17%` 是点测光，
> 右下角是直方图——四者读的是同一帧。菜单五个页签、功能页十七项可调，
> 摇杆的四个方向由机身自己学习后写进 `MAGIC.CFG`。
>
> **还不能用的**：官方 ML 菜单（`handle_buttons()` 在这台机器上从未被调用，
> 所有 `FEATURE_*` 键处理都是死代码）、模块、RAW 视频、快门半按。
> 完整清单和已知错误的常数见
> [`platform/5DS.114/EXPERIMENTAL.md`](platform/5DS.114/EXPERIMENTAL.md)。
>
> **这是进行中的开源移植，不是 ML 官方发行版**：刷写第三方固件有风险。

![斑马纹与对焦峰值同时工作](platform/5DS.114/shots/20261209-peaking-zebra.jpg)

*2026-12-09，step 124。绿色为对焦峰值，红色斜线为过曝斑马纹，中央 `17%` 是
点测光，右下角是直方图。屏幕上那两道红十字与白色横线是校准网格——它从
step 113 起默认开启，step 125 起关闭（诊断页 INFO 可再打开）。*

### 更早的证据（2026-12-07，step 75）

![5DS LV 取景界面叠加里程碑](screenshots/5ds-lv-overlay-cover-2026-12-07.png)

| 纯黑 `0%` | 日常 `92%` | 纯白 `100%` |
|---|---|---|
| ![纯黑](screenshots/5ds-lv-overlay-black-2026-12-07.jpg) | ![日常](screenshots/5ds-lv-overlay-daily-2026-12-07.jpg) | ![纯白](screenshots/5ds-lv-overlay-white-2026-12-07.jpg) |

*同一个 ML 叠加在三种场景下的实拍（2026-12-07）。屏幕中央的百分比是 ML 的
点测光，右下角彩色小框是 ML 的 RGB 直方图；上方带 5 列网格的大方框是 Canon
自己在 M 挡下的原生直方图，可作对照。注意 ML 是 YUV 显示缓冲隔像素抽样的
RGB 直方图，Canon 是传感器/JPEG 的亮度直方图，形状不会像素级一致——我们对齐
的是黑白峰位与百分比。step 75 修的采样几何尚未烧卡验证，见下文。*

下面按时间倒序保留更早的证据：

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
| **删除键呼出 ML 菜单**（与官方 ML 相同） | **已在真机验证** |
| **Canon 自己的菜单（MENU 键）** | **ML 不再占用** |
| **官方 overlay 特性集编译进固件**（step 72） | **已启用** |
| **LV 取景界面 OSD 叠加**（Histogram / Zebra / Waveform / Vectorscope / Spotmeter / False Color / Cropmarks） | **已在真机确认可见** |
| **直方图 / 点测光随黑白场景变化** | **已在真机确认（step 74 帧地址修复后）** |
| **BM2LV 采样几何与 1920×1080 真实帧同步** | 已实现，待烧卡验证（step 75） |
| **`MAGIC.CFG` 配置持久化 / 关 Overlay 即时清屏** | 已实现，待烧卡验证 |
| **卡上独立 `OVL.TXT` 自检（52 项，不被环形日志覆盖）** | 有，由 parked 任务写出 |
| 自建 bring-up 菜单 → 官方 `Overlay` 菜单体系 | 未桥接（下一步，被 GUI 事件注入禁令挡着） |
| EDMAC / RAW / MLV / 双 ISO / 音频 | 还没有 |
| 大分区 / exFAT | 还没有 |
| **UHS-I 高速 SD 卡（5D3 没有的硬件）** | **已识别，见 step 77/78** |
| **双卡分条写入 `card spanning` 白名单接入 5DS/5DSR** | 已预埋（需两张卡），等 RAW 后端 |
| **单 SD / 单 CF / 双卡带宽实测（写 `UHS.TXT`）** | 已加，待上机跑一次 |

### Step 77 / 78：5DS 的高速 SD 卡，是 5D3 没有的

5D3 的 SD 槽是老规格（约 20 MB/s，不支持 UHS-I）—— 更糟的是，**只要插了
任何 SD 卡，5D3 会把整机缓存速度拖到最慢那张卡的 20 MB/s**，连 1000x CF
也跟着变慢；想高速连拍就得把 SD 槽空着。5DS / 5DS R 的 SD 槽是
**UHS-I SDR104**，机身实测持续写入约 **62–72 MB/s**（PC 上标称 95 MB/s 的
卡在这台机身上跑不满；SDR104 的 104 MB/s 是总线理论值，扣掉协议开销、
NAND 写入放大和控制器调度后，实测就是 60–85 MB/s 这一档）。`ROM1.BIN` 里
有完整的固件证据：`"SD initialize end speed=%d clock=%d UHS=%d"`、
`SddomUHSSetAccessMode`、`_SwitchSDR50_SD` / `_SwitchSDR104_SD`、
`SetUHSMod` / `IsUHS`。

**在只用一张 SD 卡的配置下，5DS 比 5D3 快约 3.5 倍**，而且 5D3 那个
「插 SD 拖慢整机」的问题不存在。这是真正属于 5DS 的硬件优势。

这带出一个上游 ML 的真实遗漏：`mlv_lite` 的 `card spanning`（把一条 RAW 流
分条同时写到 `A:/` CF 和 `B:/` SD）只对 `5D3 / 7D2` 开放 —— 偏偏 5D3 的 SD
太慢几乎没收益，而 SD 够快的 5DS 反而被排除。step 77 把 5DS/5DSR 接进这个
判定；**但分条必须两张卡都在，对只有 SD 的机器用不上**。

step 78 修的正是这个：我把 `Debug → Benchmarks → Card Benchmarks` 里的
`UHS-I card write probe (5DS)` 改成自适应，单 SD、单 CF、双卡并发三种
配置都能测（单卡时跑 3 遍取最好，避开冷启动和 NAND GC），结果写进卡上的
`UHS.TXT`。**下次上机只插那张 UHS-I SD 卡跑一次，就能拿到这台机器的真实
持续写入速度**，顺便验证 `get_shooting_card()` 有没有正确指向 `B:/`。

需要说清楚的边界：单 SD 约 70 MB/s，8K UHD 12bit 24p 仍需 1194 MB/s
（**差约 17 倍**）；即使双卡分条到约 210 MB/s 也差约 5.7 倍，而且固件里
根本没有 4K/8K 输出模式、LV 缓冲是降采样过的。所以 **8K 连续视频依然
不可行**。这个优势真正兑现的是 1080p 10bit 24p RAW（约 62 MB/s，单 SD 刚好
够，5D3 单 SD 连这一档都跑不了）、50MP RAW 连拍/延时的清缓存速度。
`CONFIG_RAW_LIVEVIEW` 还没移植，`mlv_lite` 目前仍不能录 —— 这次是接好
接口和测量，不是声称功能已可用。

**上机时一并确认**：`UHS.TXT` 里的 `shooting_card` 一行。5DS 定义了
`CONFIG_DUAL_SLOT`，`get_shooting_card()` 的编译期默认值是 `A:/` CF，靠通用
prop `PROP_CARD_SELECT` 在运行时改成实际卡槽 —— 这个 prop 在本移植上
**从未上机验证过**。如果只插 SD 卡而它仍显示 `A`，说明剩余空间、文件
编号、间隔拍摄都指向一张不存在的 CF 卡，需要单独修 `fio-ml.c`。
完整账目见 PORTING-NOTES §11.4 / §11.6 / §11.7 / §11.8。

**关于 SD 超频**：上游 ML 真有 `sd_clock` 模块（5D3 上能把 20 MB/s 的 SD 槽
超到 160–240 MHz），但它是 DIGIC 4/5 专用：靠 `patch_hook_function`（5DS 上
是 `WEAK_FUNC(ret_0)` 空壳）、硬编码 `0xFF...` 函数地址和 `0xC04006xx`
MMIO 寄存器。5DS 是 DIGIC 6，ROM 里连 `sd_setup_mode` 都零命中，用的是
`Sddom*` 驱动栈；而且 SD 本来就跑在 UHS-I 顶格 SDR104（208 MHz）。所以
**没加、也不能照搬** —— 盲目写时钟寄存器会打到未知外设。step 79 做的是
只读诊断：`UHS.TXT` 会算「实测 / 104 MB/s 总线」达成率，低于 60% 才值得
去逆向 `SddomChangeClockSpeed`，否则瓶颈在卡，超频没意义。

### Step 80：把相机当成自己的调试器（运行时自省）

「能不能放个程序在卡里，一次上机带回来尽可能多的数据？」—— 能，而且对
这台机身特别值：静态 ROM 里缺 `mvr_config`、EDMAC、RAW 这些符号，但运行时
RAM 里它们全都被接好了。

**为什么不直接用官方 `prop_dump()`**：它依赖 `prop_get_value()`，而这个
stub 在本移植**从来没接上**（所有机型都把它注释成 `unsafe`，5DS 的
`stubs.S` 里干脆没有）。所以这个 port 一直用的是被动监听
`global_property_handler`，而不是主动查询。

step 80 没有新增探针，而是把**原本全挤进 `B2.TXT`（8 KB 环形日志，几秒就
覆盖）的各路数据各自写成独立文件**，另外补上两类从没导出过的东西。开机约
20 秒后（避开 Canon 启动窗口，Err 70）自动跑一次，也可以从
`Debug → Benchmarks → Runtime Introspection` 手动重跑：

| 文件 | 内容 |
|---|---|
| `INTRO.TXT` | 清单：时间、卡槽检测、ROM 映射、内存布局 |
| `PROPS.TXT` | 完整 prop 通知事件流（序号 / ID / 值 / ASCII） |
| `HOOKS.TXT` | 8 个钩子命中数、采样到的任务表、52 项 overlay 状态 |
| `MEMXREF.TXT` | DryOS 对象池里**所有指向 Canon ROM 的 32 位指针** → 活的虚函数表 / 回调 |
| `MEMIDX.TXT` | LV 帧 / vram 指针周围 64 字节的 hex+ASCII 原始字节 |

`MEMXREF.TXT` 是真正的「另类反编译」：不用反汇编器，直接拿运行时结构体里的
函数指针，按 `file_offset = VA - 0xFE0A0000` 回查已有的 32 MB `ROM1.BIN`。
被多处引用的大概率是核心分发器，没匹配上 `stubs.S` 的就是下一步要反汇编的
新入口。

配套 `tools/introspect_parse.py` 是**给我用的离线解析器**：把五个文件变成
`INTRO_SUMMARY.md`，自动跟 `property.h`（255 个 `PROP_*` 名）、5DS 专属
stubs（87 个地址）和 `ROM1.BIN` 做交叉引用，命名 prop、标出从未触发的钩子、
聚类 ROM 目标、解析结构体字节。已用合成数据本地自测通过。

全程只读：不写寄存器、不做 `prop_request_change`、不碰启动窗口，所有指针
先做范围/对齐检查；输出显式写 `B:/`（因为 `SHOOTING_CARD` 默认是 `A:/` CF，
而你没有 CF 卡）。固件自带的 `dump_file` stub 虽被找到，但标注是
`UNVERIFIED - mid-function`，**没有调用**。完整说明见 PORTING-NOTES §11.9。

**下次上机**：只放 `autoexec.step80.bin`（若要手动重跑再放 `bench.step80.mo`
和更新后的 `ML/MODULES/5DS_114.sym`），开机等约 30 秒、关机取卡，把五个
`.TXT` 拿回来跑解析器即可。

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

## 里程碑：官方 LV 叠加真正画进取景界面（step 72 → 75）

用户明确要求「参考魔灯官方」：功能必须在取景画面上，菜单只放开关。做到之后，
又花了四版才让叠加**读到真实画面**而不是冻结数据。四个根因：

1. **`FEATURE_GLOBAL_DRAW` 等宏缺失** —— 这个 port 的 `features.h` 是从零写的
   最小集，没有 include `all_features.h`。`get_global_draw()` 的整个函数体在
   `#ifdef FEATURE_GLOBAL_DRAW` 里，于是编译成空函数恒返回 0，官方叠加永不画。
   step 72 补齐 9 个 overlay feature 宏后，取景界面第一次出现 ML 内容。
2. **LV 帧地址别名 `0x7F…` 被 `CACHEABLE()` 翻成 `0x3F…`** ——
   `DispVCtrl+0x78` 在 5DS 上是 `0x7F424000 / 0x7F81E800`，Canon 从这个
   uncached view 写帧；通用宏 `CACHEABLE(x) = x & ~0x40000000` 把地址改到
   静态区，官方 histogram / spotmeter / zebra 全部读到冻结内存。诊断页的
   `lvp_draw_hist()` 一直读裸指针、一直有真实起伏，正是这条证据。
   **没有全局改 `CACHEABLE()`**（FIO 读写、EDMAC、RAW 都依赖它），只对 LV
   帧读取路径做外科式覆盖：`get_yuv422buffer()` / `get_yuv422_vram()` /
   `get_spot_motion()` / focus-peak。
3. **`lv_luma_is_accurate()` 门控与 `MAGIC.CFG` 从未加载** —— 照片模式要求
   `get_expsim() && digic_iso_gain_photo == 1024`，`draw_zebras()`、waveform、
   false color 全被它挡住。ROM 逆向确认 `0x80000034`
   （`PROP_LIVE_VIEW_VIEWTYPE`）在 5DS 属性注册表里有效、ML 侧 handler 也在，
   问题出在相机当前 ExpSim 状态/通知链路，bring-up 阶段强制放行并记录原值。
   同时 `CONFIG_BRINGUP_NO_CARD_EARLY` 让 `config_load()` 从未执行，开机回落
   默认 `global.draw=3 / zebra.draw=1`；现在由 parked 任务在开卡后加载，开关
   只置 RAM 标志、由 parked 任务走官方 `config_save()` —— **GUI 钩子全程不碰卡**。
4. **BM2LV 采样几何不同步** —— `lvp_apply_vram()` 把 `vram_lv` 换成探测到的
   真实帧 1920×1080 / pitch 3840，但 `_update_vram_params()` 没有 5DS 表项，
   `bm2lv.sx = bm2lv.sy = 1024`（1:1，720×480）。官方直方图因此只扫到真实帧
   左上角约 1/6，中央点测光取的是 (360,240) 而不是 (960,540) —— 这就是
   「会变了但不准」。step 75 新增 `lvp_sync_bm2lv()`，按探测尺寸推导官方 1080p
   那套变换（`sx=sy=2048, tx=240, ty=60`）并重建 `bm2lv_x_cache`，只改读帧
   映射、不动 OSD 绘制坐标。

`OVL.TXT` 是独立于 `B2.TXT` 8KB 环形日志的诊断文件，由 parked 任务写出，
step 75 扩到 52 项：门控拆解、五个 LV 帧地址、bm2lv 几何 8 项、直方图自检 4 项。
判据：五个地址同为 `0x7F…`；纯黑 `hist_bin0 ≈ hist_total` 且 `hist_peak=0`，
纯白 `hist_bin127 ≈ hist_total` 且 `hist_peak=127`。四个 `features.h` 开关
互相独立，可一次烧卡二分定位回归。完整记录见
**[`platform/5DS.114/PORTING-NOTES.md`](platform/5DS.114/PORTING-NOTES.md)** 第 9、10 节。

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

## 里程碑固件与发布

step 75 的预编译 `autoexec.bin`（320256 B，MD5 `133db1467f1d27813657fca2db02a784`，
全文 XOR `0x0`）附在
**[Releases](https://github.com/r4x2t7/magiclantern-5ds/releases)**，
不含 step 74 之前的旧版本；直接烧它即可，不用先烧 step 74。写卡后务必核对
本地/卡内 MD5 一致。上机跑一轮 LV，把卡放回读卡器，看 `OVL.TXT` 的 52 项自检。

* **在线成果展示页**：<https://ml-5ds-lv-overlay.app.workbuddy.host/?sharecode=66CTILHG4M>
* **魔灯论坛发布帖（英文正文，可直接复制发布）**：[`FORUM_POST_MILESTONE.md`](FORUM_POST_MILESTONE.md)
* **Releases（固件 / 封面 / 展示页 / 三张实拍）**：<https://github.com/r4x2t7/magiclantern-5ds/releases>

### step 76 · 全功能实验版（尚未上机验证）

把官方 `all_features.h` 完整继承进来（5D3 的 `features.h` 就是一行 include），
并打通官方 ML 菜单的按键路径。**启用功能从 12 个增至 79 个**（官方全集 121 个，
其余依赖 DIGIC 6 世代尚未移植的后端，逐项依据见 `PORTING-NOTES.md` 第 11 节）。
固件 `autoexec.step76.bin`：438048 B，MD5 `99cbc62110661e30db27893124c5e3db`，XOR `0x0`。

> ⚠️ **实验版**：这一版释放了 `CONFIG_PROP_REQUEST_CHANGE`（会写 Canon 属性）、
> 官方菜单按钮桥接，以及 79 个功能的按键处理，**全部未在真机验证**，可能导致
> 相机异常。要稳定请烧 step 75；要试功能就烧这一版，出问题把 `features.h`
> 顶部的 `CONFIG_BRINGUP_ALL_FEATURES_TRIAL` 注释掉即可完整回退到 step 75。

关于 **8K 录制**：ROM 的 VramController 模式表最高只到 `FHD60P`（1080p），
`4K`/`8K`/`UHD` 无真实分辨率路径；8K/24 的 12bit RAW 约需 **1.2 GB/s**，
是这台机身最快 CF 卡（约 160 MB/s）的 **8 倍**。结论与真正能发挥 50.6MP
传感器的路线（50MP RAW 延时 → 8K 延时片、Dual ISO、EDMAC/RAW 前置条件）见
`PORTING-NOTES.md` 11.4 / 11.5。

## 相关链接

* 上游：[`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)
* Magic Lantern 官网：<https://www.magiclantern.fm/>
* 魔灯论坛 5Ds / DIGIC 6 讨论串：<https://www.magiclantern.fm/forum/index.php?topic=22267.0>
* 上游原始 README 保留为 [`README.upstream.md`](README.upstream.md)

> ⚠️ **免责声明**：这是实验性、进行中的移植，不是 Magic Lantern 官方发行版，
> 也未经 ML 开发团队审核。刷写第三方 `autoexec.bin` 可能导致相机异常或失去保修，
> 请自行评估风险。直方图/斑马纹阈值、UYVY 字节序等精度问题仍在迭代。

## 许可

GPL，与 Magic Lantern 一致。ML 不是破解固件，它是**和 Canon 自己的软件并行运行
的独立程序**，从卡上加载，唯一的改动是让相机能够运行卡上的程序。
