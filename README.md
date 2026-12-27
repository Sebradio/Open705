> [!WARNING]
> **⚠️ Avertissement & Remerciements / Disclaimer & Credits ⚠️**
>
> Ce dépôt est un fork expérimental basé sur le travail initial d'**Open705** — un grand merci à son créateur et aux contributeurs d'origine pour la qualité de leur travail de départ.
> Les outils et modifications présentés ici ont été développés avec l'assistance de l'intelligence artificielle, à des fins d'expérimentation et de partage.
> **Responsabilité :** L'utilisation de ces firmwares et outils se fait entièrement à vos propres risques. L'auteur de ce dépôt ne saurait être tenu responsable d'un mauvais usage, d'un dysfonctionnement ou de toute détérioration de votre équipement radio.
>
> *This repository is an experimental fork based on the original **Open705** project — many thanks to its creator and original contributors for their foundational work.*
> *The tools and modifications in this repository were developed with the assistance of artificial intelligence for experimentation and sharing purposes.*
> ***Disclaimer:** Use of these firmwares and tools is entirely at your own risk. The author of this repository cannot be held responsible for any misuse, malfunction, or hardware damage to your radio equipment.*
# Open705 — Icom IC-705 开源固件

[English](README.en.md) · **[下载](https://github.com/va3bpf/Open705/releases/latest)** · **[安装手册](docs/install.zh.md)** · [支持这个项目](#支持这个项目)

Open705 是 Icom IC-705 的开源替代固件，覆盖电台的全部可编程部分：ARM 主程序、SHARC DSP 程序和 FPGA 设计。
它从 SD 卡启动，不改动电台内的原厂固件；拔掉 SD 卡或开机时按住 POWER，电台照常进入原厂固件。

> 本项目与 Icom 无关，不由 Icom 制作、支持或认可。使用风险自负。

<p align="center">
  <img src="docs/images/screen-wfm-stereo.png" width="400" alt="WFM 立体声广播：RDS 电台名、立体声图标，频谱显示整个 FM 广播波段">
  <img src="docs/images/screen-span.png" width="400" alt="0–32 MHz 频谱：一屏显示整个 HF">
  <img src="docs/images/screen-filter.png" width="400" alt="滤波器弹窗：带宽、双 PBT、形状和真实响应曲线">
  <img src="docs/images/screen-history.png" width="400" alt="接收记录：DMR、D-STAR、NXDN、P25、YSF、M17">
  <img src="docs/images/screen-battery.png" width="400" alt="SET > Battery：供电、电池电压、充电状态">
</p>
<p align="center">
  <img src="docs/images/screen-web.png" width="808" alt="内置网页：电台屏幕、旋钮、按键和立体声音频">
</p>

## 原厂固件没有的功能

| 功能 | 说明 |
|---|---|
| WFM 立体声和 RDS | 收到导频自动解码立体声，耳机和网页分左右声道；显示电台名和电台文字 ¹ |
| 0–32 MHz 频谱 | 一屏显示整个 HF，宽度任意设定；原厂最大 ±500 kHz ¹ |
| 更宽的滤波器 | SSB 最宽 5.0 kHz，可用于 eSSB（原厂 3.6 kHz）；弹窗画出滤波器的真实响应 |
| 200–400 MHz 接收 | 原厂不开放的频段，仅接收 |
| 多种数字语音 | DMR、YSF、P25、NXDN（4800/9600）、M17 收发；原厂仅 D-STAR |
| 内置网页 | 浏览器里看屏幕、听立体声、触摸、按键、调旋钮，无需安装软件 |
| 电源信息 | 状态栏显示电量、充电、DC 或 USB 供电；SET > Battery 显示电压、电流和 USB 口类型 |
| 参考频率自动校准 | 以 WWV 或 CHU 为基准校准参考振荡器 |
| 命令行和 TCI | 经 USB 或 Wi-Fi 更新程序、截屏、看日志；TCI（仅接收）供 SDR 和解码软件使用 |
| 完全开源 | ARM、SHARC、FPGA 三部分都可以修改和自行编译 |

¹ 需要使用 Open705 的 FPGA 设计（见下文）。

## 现状

未实现的菜单项和按键会显示 "not yet"。

| 方面 | 能用的 | 还没有的 |
|---|---|---|
| 接收 | SSB、CW、RTTY、AM、FM、WFM；AGC、NB、NR、陷波、前置放大、衰减；每个模式各自保存滤波器（带宽、双 PBT、SHARP/SOFT）；读取本机 EEPROM 中的接收校准 | |
| 发射 | HF 至 50 MHz、144 MHz、430 MHz，各波段已在假负载上验证；FM、数字模式；SSB 和 AM 有 ALC，SSB 有 COMP；CW 有电键和自动键（Iambic A/B、BUG、STRAIGHT）、侧音、BK-IN 半插入 | 话筒增益校准、TBW（固定 300–2700 Hz）；CW 全插入和电键存储；RTTY 的 FSK |
| 数字语音 | D-STAR、DMR、YSF、P25、NXDN、M17 收发，声码器运行在 ARM 上；呼号和各模式 ID 在 SET > My Station；接收记录 | |
| 显示与操作 | 原厂布局的主屏幕和触摸；主旋钮、按键和各旋钮；条形表（Po、SWR、ALC、COMP、VD、ID）；频谱和瀑布图 | 界面字体只有 Regular 字重 |
| 音频 | 喇叭、立体声耳机（状态栏显示耳机图标）、蓝牙耳机 | USB 音频 |
| 连接 | Wi-Fi 网页和命令行（TCP 7050）、TCI 仅接收（TCP 40001，默认关闭）；蓝牙耳机音频和 PTT；GPS 卫星图、网格坐标、GPS 时间 | 网页发射；CI-V（USB 和网络），RS-BA1 和 Icom 应用无法连接；蓝牙配对新设备（原厂配对过的耳机可直接用） |
| 电源 | 开机充电；电量、电压、电流；电量低时提示，电池耗尽且没有 DC 时不发射 | |
| 菜单 | SET 中的 Function、Time Set、WLAN Set、My Station、Battery；SCOPE、CS、CD、GPS、KEYER | SET 的其余分组；AUDIO、VOICE、METER、SWR、MEMORY、SCAN、MPAD、RECORD、DV MEMORY、DV A-RPLY、DV GW、PICTURE、DTMF、PRESET；SPEECH、CALL、MPAD、SCAN 键 |

### Open705 的 FPGA（测试中）

`fpga/` 中是我们自己的 FPGA 设计，已在电台上实现 HF 接收、WFM（向 SHARC 输出 192 kHz 复合信号）、
宽频谱，以及 HF、50 MHz 和 V/UHF 发射，输出功率与原厂相当。将它以 `FPGATEST.BIN` 放到卡上即启用；
若加载失败，系统自动改用原厂的 `FPGA.BIN`，保证电台始终能够启动。

## 下载和安装

每个版本的程序在 [Releases](https://github.com/va3bpf/Open705/releases) 页面下载。

**先备份电台**：主 flash 和两颗 EEPROM，EEPROM 里是这台电台的校准数据。安装只改主
flash 的 bootstrap，通过电台自带的固件升级功能写入；升级时断电的话，电台只能靠 flash
编程器和备份救回来。详细步骤、恢复原厂的方法和出问题时怎么办，见
[安装手册](docs/install.zh.md)。

## 启动流程

1. `hook/` 为你自己的官方固件包（`705E140.dat`）中的引导程序打补丁，通过电台自带的固件升级功能安装；
   重新安装官方固件包即可移除。
2. 短按 POWER 开机时，若 SD 卡上有 `\IC-705\BOOT.BIN` 则启动它（`src/boot`）；按住 POWER 开机进入原厂固件。
   详见 `docs/card.md`。
3. `BOOT.BIN` 启动 `\IC-705\APP.BIN`（`src/app`）；若 USB 已连接电脑，则进入 remote mode，
   由 `tools/ic705_update.py` 经 USB 串口更新程序。
4. `APP.BIN` 加载 FPGA（优先 `FPGATEST.BIN`，否则 `FPGA.BIN`），再从 `DSPPROG.BIN` 加载 SHARC。

## 路线图

- **以 Open705 的 FPGA 为默认**（`docs/fpga/PLAN.md` 第 10–13 步）：完成全波段接收测试，
  发射谐波和杂散与原厂对比，然后以我们的设计替代 `FPGA.BIN`，原厂设计保留为按键切换。
  后续可实现连续宽频谱和第二接收机。
- **副 CPU 固件**（STM32L051，负责锁相环、按键和背光）：原厂程序的规格和升级协议已整理在
  `docs/ic705/SUBCPU.md` 和 `SUBCPU_UPDATE.md`，程序框架在 `src/sub/`。
  它保留 Icom 的 8 KB 引导程序，出错时始终可以重新刷写；尚未在电台上使用。

## 编译

一条命令，编译器也自动下载：

```sh
python3 build.py
```

- **Linux**（x86-64 或 aarch64，比如树莓派）需要先装：
  `sudo apt install build-essential gcc-multilib git curl python3`
- **Windows** 用 `python build.py`，需要装好 WSL（`wsl --install`，并在 WSL 里装上面那些包）。
  它不在 Windows 磁盘上编译：先把代码拷到 WSL 自己的磁盘（`~/open705`），在那里编译，
  再把结果拷回来。

第一次运行会下载和编译这些东西。编译器放在 `~/.cache/open705/`，每台机器只装一次，所有克隆共用；
FreeRTOS 和 LVGL 放在 `src/third_party/`（不进 git）：

- ARM 编译器：Arm 官方的 GNU Arm Embedded Toolchain 9-2020-q2-update（约 140 MB，
  核对 SHA-256），电台上测试用的就是这个版本。PATH 里已经有这个版本就直接用，不下载；
- FreeRTOS 和 LVGL；
- SHARC 编译器：[va3bpf/sharc-toolchain](https://github.com/va3bpf/sharc-toolchain)，
  按固定的提交克隆，再自动编译（约半分钟）。

结果在 `build/card/IC-705/`，直接拷到卡上的 `\IC-705\`：

| 文件 | |
|---|---|
| `BOOT.BIN`、`APP.BIN` | ARM 程序 |
| `DSPPROG.BIN` | 我们的 SHARC 程序 |
| `FPGA.BIN` | FPGA，从 Icom 官方固件包里取出 |
| `Firmware/705SDB40.dat` | 打过补丁的固件包，用来安装钩子 |

后两个是从 Icom 的官方固件包做出来的，只有把 `705E140.dat` 放进 `firmware/` 才会生成
（见[安装手册](docs/install.zh.md)）。`python3 build.py --test` 还会跑主机上的测试。

我们的 FPGA 另外编译，目前只支持 Windows：需要 Intel 的 Quartus Prime Lite（免费），装在 WSL 的
Ubuntu-22.04 里。安装包从 Intel 网站下载，放进 `private/fpga/` 后运行 `fpga/setup.ps1`
（见 `docs/fpga/TOOLS.md`）：

```sh
python fpga\build.py trx
```

结果是 `fpga/build/trx/FPGA.BIN`，以 `FPGATEST.BIN` 的名字拷到卡上的 `\IC-705\`。

## 目录结构

| 路径 | |
|---|---|
| `hook/` | 给原厂 loader 打的补丁，从卡上启动 `BOOT.BIN` |
| `src/boot/` | `BOOT.BIN`：启动 `APP.BIN`，或进入 USB remote mode |
| `src/app/` | `APP.BIN`：电台主程序 |
| `src/ui/`、`src/gui/` | 各界面；LVGL 在 LCD 上的移植 |
| `src/board/` | 各型号电台不同的部分：内存布局、LCD、程序的链接地址（`ic705/`） |
| `src/drivers/`、`src/lib/`、`src/fs/`、`src/remote/`、`src/rtos/` | 硬件驱动、工具函数、FAT、远程访问、本芯片上的 FreeRTOS |
| `src/modes/`、`src/vocoder/` | 数字语音模式及其声码器 |
| `src/wifi/` | Wi-Fi 模块、网页和网络命令行 |
| `src/dsp/` | SHARC 程序 `DSPPROG.BIN` |
| `src/sub/` | 我们自己的副 CPU 程序（框架，还没用上） |
| `fpga/` | 我们的 FPGA 设计（SystemVerilog）、管脚表、编译和仿真 |
| `src/tests/` | 主机上运行的测试 |
| `decoder/` | 读取 Icom 的 `.dat` 固件包（来自 sq6emm） |
| `tools/` | USB 更新、编译脚本、SHARC 工具 |
| `docs/` | 文档 |

## 文档

- `docs/install.zh.md`（[English](docs/install.md)）：备份、安装、恢复原厂、救砖
- `docs/card.md`：SD 卡上的程序、remote mode、命令行和 TCI
- `docs/ic705/BOARD.md`、`IO_MAP.md`：硬件
- `docs/ic705/DSP_BOOT.md`、`DSP.md`：DSP 和 FPGA、它们的启动、ARM 与 SHARC 之间的通信字，
  以及我们的 SHARC 程序
- `docs/fpga/PLAN.md`、`PINS.md`、`TOOLS.md`：我们的 FPGA：开发步骤和每步的测量结果、管脚、工具
- `docs/ic705/SUBCPU.md`、`SUBCPU_UPDATE.md`：副 CPU 和它的升级协议

技术文档目前只有英文。

## 支持这个项目

Open705 是业余时间做的免费项目，开发和在电台上测试要花不少时间和 AI 工具的费用。
如果它对你有用，欢迎捐赠，支持后续的维护和新功能。

- **微信赞赏**：扫下面的赞赏码
- **Ko-fi**（信用卡等，国外用户）：<https://ko-fi.com/opendmr>
- **PayPal**（可用 PayPal 余额，不需要信用卡）：<https://paypal.me/va3bpf>

<p align="center">
  <img src="docs/donate/wechat.jpg" width="240" alt="微信赞赏码">
</p>

<a href="https://ko-fi.com/opendmr"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="在 Ko-fi 上支持"></a>

## 许可证

MIT，个别文件头另有说明的除外；见 `NOTICE.md`。不含任何 Icom 代码。
