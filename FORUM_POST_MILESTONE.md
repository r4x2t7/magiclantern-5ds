# 魔灯论坛里程碑发布帖（复现 `FORUM_POST.md` 的方式）

> **用法**：把下面「英文正文」整段复制到
> <https://www.magiclantern.fm/forum/index.php?topic=22267.0> 回复框，或在
> <https://www.magiclantern.fm/forum/index.php?board=6.0> 新开主题后粘贴发送。
> **中文说明只是给你看的，不要一起发。**
>
> 说明一下之前那次「论坛求助」到底是什么方式：我写好一份英文帖文存成
> `5ds-files/FORUM_POST.md`，由你复制到论坛手动发 —— 我并没有论坛账号登录态，
> 也不会自动发帖。这次按完全相同的流程复现，只是内容从「求助」换成了「进展汇报」。

## 建议标题

```
EOS 5Ds (1.1.4) - ML overlays now drawing on the LiveView image - progress report
```

## 英文正文（直接复制）

```text
EOS 5Ds (1.1.4) - ML overlays now drawing on the LiveView image - progress report

Hi all,

A while back I was looking into getting a ROM dumper onto a 5Ds with firmware 1.1.4 (dual DIGIC 6). That path worked out, and I have since been bringing up Magic Lantern on that body as an independent experiment. Today there is a milestone worth reporting: upstream ML overlays now draw on the screen, and the histogram / spotmeter readout follows the scene.

[img]https://raw.githubusercontent.com/r4x2t7/magiclantern-5ds/dev/screenshots/5ds-lv-overlay-cover-2026-12-07.png[/img]

What actually works

- autoexec.bin boots, ML stays alive, the body shoots and plays back normally.
- ML menu opens on the erase key; Canon keeps MENU. The GUISTATE_IDLE guard is used, as upstream ML does, so the two menus never show at once.
- The overlay feature set is compiled in (Global Draw, Zebra, Histogram, Waveform, Vectorscope, Spotmeter, False Color, Cropmarks) and drawn as OSD overlays, not as pages inside a home-grown menu. The menu holds only the switches.
- Real-shot check on the rear screen: a pure black scene reads 0%, an everyday scene 92%, a pure white scene 100% at the ML spotmeter, and the small RGB histogram at the bottom right moves its peak with the scene. Canon's own luminance histogram in M mode is right there as a reference.

[img]https://raw.githubusercontent.com/r4x2t7/magiclantern-5ds/dev/screenshots/5ds-lv-overlay-black-2026-12-07.jpg[/img]
[img]https://raw.githubusercontent.com/r4x2t7/magiclantern-5ds/dev/screenshots/5ds-lv-overlay-daily-2026-12-07.jpg[/img]
[img]https://raw.githubusercontent.com/r4x2t7/magiclantern-5ds/dev/screenshots/5ds-lv-overlay-white-2026-12-07.jpg[/img]

Four things that were actually wrong (in case anyone hits the same on DIGIC 6)

1. Missing FEATURE_GLOBAL_DRAW and friends. This port's features.h is a from-scratch minimal set and never included all_features.h. The whole body of get_global_draw() sits inside #ifdef FEATURE_GLOBAL_DRAW, so it compiled to an empty "return 0" and no upstream overlay ever drew. Enabling the nine overlay feature macros fixed that.

2. The LV frame pointer alias. DispVCtrl+0x78 gives 0x7F424000 / 0x7F81E800 on this body (an uncached alias), while the generic CACHEABLE(x) = x & ~0x40000000 turns it into 0x3F42xxxx, so upstream histogram / spotmeter / zebra all read a frozen static view. A diagnostic page that read the raw pointer had shown real peaks all along - that was the giveaway. Fixed surgically on the LV frame read paths only (get_yuv422buffer, get_yuv422_vram, get_spot_motion, focus peak). I did NOT change CACHEABLE globally, since FIO, EDMAC and RAW depend on it.

3. lv_luma_is_accurate() and config never loading. Photo mode wants get_expsim() && digic_iso_gain_photo == 1024; draw_zebras(), waveform and false color were all blocked by it. ROM inspection confirmed 0x80000034 (PROP_LIVE_VIEW_VIEWTYPE) is valid in this body's property table and the ML handler exists, so the bring-up forces the gate open and logs the original values. Separately, CONFIG_BRINGUP_NO_CARD_EARLY meant config_load() never ran, so MAGIC.CFG was ignored and every boot fell back to global.draw=3 / zebra.draw=1. Loading and saving now happen from a parked task after the card opens; GUI hooks never touch the card (an earlier Err 70 lesson).

4. BM2LV sampling geometry. The probe found a 1920x1080 frame with pitch 3840, but _update_vram_params() has no 5Ds entry and left bm2lv at 720x480 1:1. Upstream histogram therefore sampled only about the top-left sixth of the real frame and the centre spotmeter read (360,240) instead of (960,540) - exactly "it changes now but is not accurate". Step 75 derives the 1080p transform from the probed size (sx=sy=2048, tx=240, ty=60) and rebuilds the x LUT. This one is NOT yet verified on the body; the card is not in the camera right now, so I am reporting the identified cause, not claiming the accuracy problem is solved.

Diagnostics live in OVL.TXT, a standalone 52-field self-report (gate breakdown, five LV frame addresses, eight geometry values, four histogram checks) written by the parked task, separate from the 8 KB B2.TXT ring log that used to rotate all the evidence away.

Where I would really value feedback

- UYVY byte order in this LV buffer. ML's UYVY_GET_AVG_Y takes bytes 1 and 3 of each 32-bit word. On a white scene, if the peak still lands mid-scale, is that the first thing to check on dual DIGIC 6, or is the display buffer already gamma / contrast processed so one should not expect 100%?
- Bridging to the official Overlay menu tree: does it fundamentally need a working MLEV_REDRAW GUI event, or is there a safe OSD refresh path without injecting events? Injecting here killed PropMgr (5D4 leftover queue addresses), so it is disabled.
- Anything obviously wrong with treating DispVCtrl+0x78 as the display frame address on this generation, or with the 1920x1080 / pitch 3840 probe result.

Links

- code and full notes: https://github.com/r4x2t7/magiclantern-5ds (branch dev, platform/5DS.114/PORTING-NOTES.md)
- prebuilt step 75 binary, cover and shots: https://github.com/r4x2t7/magiclantern-5ds/releases
- online showcase with the photos and the write-up: https://ml-5ds-lv-overlay.app.workbuddy.host/?sharecode=66CTILHG4M

Two things I want to be explicit about

- This is an independent, experimental bring-up. It is NOT an official Magic Lantern release, not reviewed by the team, and I am not recommending anyone flash it - flashing a third-party autoexec.bin carries the usual risks.
- Per the ML LLM policy (LLM_POLICY.md in the simplified tree): a substantial part of the glue and bring-up code in this fork was produced with LLM assistance, and I am flagging that transparently. I am NOT proposing to merge any of it upstream and I am not presenting it as a contribution - this post is a progress report and a request for technical feedback only. No large generated code blocks are included here.

Thanks for reading, and thanks to everyone whose earlier 5Ds / DIGIC 6 notes made any of this possible.

-- r4x2t7
```

## 中文对照（给你看，不要发）

大家好：

之前我在琢磨怎么给 5Ds（1.1.4，双 DIGIC 6）弄一个能用的 ROM dumper，后来这条路走通了，
之后就一直在这台机身上独立折腾 Magic Lantern 的 bring-up。今天有个里程碑值得汇报：
**官方 ML 的叠加已经画到屏幕上了，直方图和点测光读数会跟着场景变。**

能跑的：`autoexec.bin` 正常开机、ML 全程存活、拍照回放正常；ML 菜单走删除键，
MENU 归 Canon（用官方那套 GUISTATE_IDLE 门控）；overlay 特性集（Global Draw /
Zebra / Histogram / Waveform / Vectorscope / Spotmeter / False Color / Cropmarks）
按官方架构作为 OSD 叠加，菜单只放开关。实拍：纯黑 `0%`、日常 `92%`、纯白 `100%`，
右下角 RGB 直方图峰位同步移动，M 挡下 Canon 原生亮度直方图可作参照。

四个真正的坑：① `features.h` 是从零写的最小集、没 include `all_features.h`，
`get_global_draw()` 整个函数体在 `#ifdef FEATURE_GLOBAL_DRAW` 里，编译成空函数恒返回 0；
② `DispVCtrl+0x78` 是 `0x7F…` uncached 别名，通用 `CACHEABLE()` 把它翻成 `0x3F…`
静态区，官方叠加全读冻结内存（诊断页一直读裸指针、一直有真实峰，就是线索），
只对 LV 帧读取路径做外科式修复，**没有全局改 `CACHEABLE()`**；
③ `lv_luma_is_accurate()` 门控 + `CONFIG_BRINGUP_NO_CARD_EARLY` 让 `config_load()`
从未执行、`MAGIC.CFG` 不生效，现在由 parked 任务延迟加载保存，GUI 钩子不碰卡；
④ 探测帧是 1920×1080 / pitch 3840，但 `bm2lv` 还停在 720×480 1:1，直方图只扫到
左上角约 1/6、中央点测光取 (360,240) 而不是 (960,540) —— 这就是「会变了但不准」。
step 75 按探测尺寸推导官方 1080p 变换并重建 x LUT，**这一版还没上机验证**，
所以只汇报定位到的原因，不声称精度问题已解决。

`OVL.TXT` 是独立于 8KB `B2.TXT` 环形日志的 52 项自检（门控、五个 LV 帧地址、
几何 8 项、直方图 4 项），由 parked 任务写出。

想请教的三点：这个 LV buffer 的 UYVY 字节序（`UYVY_GET_AVG_Y` 取 32-bit word 的
第 1、3 字节）；桥接到官方 Overlay 菜单是否必须依赖可用的 `MLEV_REDRAW` GUI 事件
（注入事件在这台机器上会打死 PropMgr）；以及把 `DispVCtrl+0x78` 当作显示帧地址、
或 1920×1080 / pitch 3840 这个探测结果，在这一代机型上有没有明显问题。

两点必须说清楚：这是独立实验性 bring-up，**不是 ML 官方发行版**，也没经团队审核，
不建议别人刷；按 `LLM_POLICY.md`，这个 fork 里相当一部分胶水/bring-up 代码由 LLM 辅助
生成，我主动声明，**不提议合并到上游、不作为贡献提交**，本帖只是进展汇报和求反馈，
也没贴大段生成代码。

## 替代发帖位置

1. **推荐**：`https://www.magiclantern.fm/forum/index.php?board=6.0`
   （DryOS Development）新开主题，比跟在老帖后面更容易被开发者看到；标题用上面那条。
2. `https://www.magiclantern.fm/forum/index.php?topic=22267.0` 回复，接在 5Ds / DIGIC 6
   既有讨论串后面，上下文更完整。
3. Magic Lantern Discord，开发者更活跃，可以把同一段英文贴过去。

## 发布前检查

- **帖尾的 AI 参与声明不要删**：上游 `LLM_POLICY.md` 明确要求「使用 LLM 必须告知 ML 团队」，
  且不接受大段 LLM 直接生成的代码作为贡献。这句是合规所需。
- 正文用的是 SMF 的 `[img]...[/img]` BBCode，图片走 GitHub raw 外链。若论坛拒绝外链图片，
  改成上传附件，或只保留「在线成果展示页」链接。
- **国内网络可能加载不了 `raw.githubusercontent.com`**（本机实测 HTTP 000，但 GitHub API
  与网页正常）。发布时已验证可用的备用图链（COS，HTTP 200），把正文里对应的 4 个
  `[img]` 整段替换即可：

  ```text
  封面  https://acc-1258344699.cos.accelerate.myqcloud.com/community/draft/8246e85b-ec97-4b8a-870c-72b11a9ace56/media/3124995c-0a28-4724-80ed-c5d48ca13f6e_cover.png
  纯黑  https://acc-1258344699.cos.accelerate.myqcloud.com/community/draft/8246e85b-ec97-4b8a-870c-72b11a9ace56/media/397755ee-f702-4133-8ad6-d67d4d152e52_lcd_black.jpg
  日常  https://acc-1258344699.cos.accelerate.myqcloud.com/community/draft/8246e85b-ec97-4b8a-870c-72b11a9ace56/media/7d74ed04-0aef-4977-b78b-3beab565f5b2_lcd_daily.jpg
  纯白  https://acc-1258344699.cos.accelerate.myqcloud.com/community/draft/8246e85b-ec97-4b8a-870c-72b11a9ace56/media/7162cc1f-bdfa-421f-a515-52f765c67828_lcd_white.jpg
  ```

  最稳妥仍是**把 4 张图作为论坛附件上传**（仓库 `screenshots/` 与 Release 里都有原图），
  这样不依赖任何外链；draft 链接日后若失效，也以此为准。
- 链接里的 Release 与展示页在发布时已上线；`OVL.TXT` 52 项自检要等 step 75 烧卡后才有实测值，
  帖子里已明确标注「尚未上机验证」，不要提前改口。
