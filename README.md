# Open705 — Icom IC-705 开源固件

[English](README.en.md) · **[安装手册](docs/install.zh.md)** · [支持这个项目](#支持这个项目)

Open705 是 Icom IC-705 的开源替代固件，覆盖电台的全部可编程部分：ARM 主程序、SHARC DSP 程序和 FPGA 设计。
它从 SD 卡启动，不改动电台内的原厂固件；拔掉 SD 卡或开机时按住 POWER，电台照常进入原厂固件。

> 本项目与 Icom 无关，不由 Icom 制作、支持或认可。使用风险自负。

<p align="center">
  <img src="docs/images/screen-wfm.png" width="400" alt="WFM 广播：RDS、S 表和频谱">
  <img src="docs/images/screen-span.png" width="400" alt="SPAN：最宽 0–32 MHz">
  <img src="docs/images/screen-mode.png" width="400" alt="模式选择">
  <img src="docs/images/screen-menu.png" width="400" alt="菜单">
</p>

## 原厂固件没有的功能

| 功能 | 说明 |
|---|---|
| WFM 的 RDS | 显示电台名（PS）和电台文字（RT），可在 SET > Function 中关闭 ¹ |
| WFM 立体声 | 收到立体声导频即自动解码，耳机左右声道分开，网页播放立体声并显示 STEREO；不插耳机时喇叭播放左右合成的声音；状态栏显示耳机和立体声图标 ¹ |
| 0–32 MHz 频谱 | 一屏显示整个 HF，宽度可任意设定；原厂最大 ±500 kHz ¹ |
| 更宽的滤波器，真实响应 | SSB 最宽 5.0 kHz，可用于 eSSB（原厂 3.6 kHz）；调整带宽、双 PBT 和形状时，滤波器弹窗画出滤波器的真实响应 |
| 200–400 MHz 接收 | 原厂不开放的频段，仅接收 |
| 多种数字语音 | DMR、YSF、P25、NXDN（4800/9600）、M17 收发；原厂仅 D-STAR |
| 内置网页 | 浏览器中显示屏幕、播放接收音频，可触摸、按键、调旋钮，无需安装软件 |
| 电源信息 | 状态栏显示电池电量（百分比或柱状，可选）、是否在充电、DC 或 USB 供电；SET > Battery 显示电压、电流和 USB 口类型；电池电量低时提示，电池耗尽且没有 DC 时不发射 |
| 参考频率自动校准 | 以 WWV 或 CHU 为基准，自动校准参考振荡器 |
| 命令行控制 | 经 USB 或 Wi-Fi（TCP 7050）：更新程序、截屏、查看日志、模拟操作 |
| TCI（仅接收） | 经 Wi-Fi（TCP 40001）向支持 TCI 的 SDR 软件和解码软件提供频率、模式、S 表和接收音频；在 `WIFI.TXT` 中设 `TCI=ON` 或输入 `wifi tci on`，默认关闭；发射类命令一律拒绝，发射时也不能改频率 |
| 完全开源 | ARM、SHARC、FPGA 三部分均可修改和自行编译 |

¹ 需要使用 Open705 的 FPGA 设计（见下文）。

## 功能一览

**接收**
- SSB、CW、RTTY、AM、FM、WFM；AGC、NB、NR、陷波、前置放大和衰减
- 每个模式各自保存接收滤波器：带宽任意设定（SSB 300 Hz – 5.0 kHz，CW 50 Hz – 3.6 kHz，AM 最宽 10 kHz），和原厂一样的双 PBT，SHARP 或 SOFT 形状，预设带宽一点即用
- 从 EEPROM 读取本机的接收校准（V/UHF 跟踪滤波器、各波段 S 表）

**发射**
- FM、SSB、AM 及全部数字模式；HF 至 50 MHz、144 MHz、430 MHz
- 手咪和蓝牙耳机 PTT；RF POWER 调节功率

**数字语音**
- D-STAR、DMR、YSF、P25、NXDN、M17，声码器运行在 ARM 上
- SET > My Station 设置呼号和各模式 ID

**显示与操作**
- 原厂布局的主屏幕和触摸操作；主旋钮、按键和各旋钮
- 原厂样式的条形表：上排 S 刻度，下排可切换 Po、SWR、ALC、COMP、VD、ID；放大频谱时显示紧凑表头
- 频谱和瀑布图，CENTER / FIX、EXPD、SPAN 设置

**连接**
- Wi-Fi：内置网页和 TCP 命令行；网络在 SET > WLAN Set 或卡上 `WIFI.TXT` 中设置
- 蓝牙耳机：音频和 PTT
- GPS：卫星图、网格坐标、位置；状态栏时钟取自 GPS 时间

**电源与校准**
- 开机状态下充电，RX/TX 和 CHARGE 指示灯
- SET > Function > REF Adjust：参考振荡器校准

### Open705 的 FPGA（测试中）

`fpga/` 中是我们自己的 FPGA 设计，已在电台上实现 HF 接收、WFM（向 SHARC 输出 192 kHz 复合信号）、
宽频谱，以及 HF、50 MHz 和 V/UHF 发射，输出功率与原厂相当。将它以 `FPGATEST.BIN` 放到卡上即启用；
若加载失败，系统自动改用原厂的 `FPGA.BIN`，保证电台始终能够启动。

## 启动流程

1. `hook/` 为你自己的官方固件包（`705E140.dat`）中的引导程序打补丁，通过电台自带的固件升级功能安装；
   重新安装官方固件包即可移除。
2. 短按 POWER 开机时，若 SD 卡上有 `\IC-705\BOOT.BIN` 则启动它（`src/boot`）；按住 POWER 开机进入原厂固件。
   详见 `docs/card.md`。
3. `BOOT.BIN` 启动 `\IC-705\APP.BIN`（`src/app`）；若 USB 已连接电脑，则进入 remote mode，
   由 `tools/ic705_update.py` 经 USB 串口更新程序。
4. `APP.BIN` 加载 FPGA（优先 `FPGATEST.BIN`，否则 `FPGA.BIN`），再从 `DSPPROG.BIN` 加载 SHARC。

## 当前限制

未实现的菜单项和按键会显示 "not yet"。

| 项目 | 现状 |
|---|---|
| 发射 | FM 和数字模式可用，各波段均已在假负载上以小功率验证。SSB 和 AM 有 ALC（语音峰值在各波段都达到 RF POWER，AM 不会过调制），SSB 有 COMP 语音压缩（FUNCTION 中开关，COMP 表显示压缩量）；尚缺话筒增益校准和 TBW 设置（固定 300–2700 Hz）。CW 有电键和自动键（ELEC-KEY Iambic A/B、BUG-KEY、STRAIGHT，MENU > KEYER 设置），侧音，BK-IN 半插入（FUNCTION 中开关，MULTI 调延时）；暂无全插入（F-BK-IN）和电键存储。RTTY 仅在按住 PTT 时发出载波，暂无 FSK |
| 蓝牙 | 不能配对新设备；原厂固件中配对过的耳机可直接使用 |
| Wi-Fi | 网页端暂不能发射；没有 CI-V over LAN，RS-BA1 和 Icom 应用无法连接 |
| CI-V、USB 音频 | 尚未实现；USB 目前只用于更新程序和命令行 |
| SET 菜单 | 已有 Function、Time Set、WLAN Set、My Station 和 Battery，其余分组尚未实现 |
| 菜单功能 | AUDIO、VOICE、METER、SWR、MEMORY、SCAN、MPAD、RECORD、DV MEMORY、CS、DV A-RPLY、DV GW、PICTURE、DTMF、PRESET |
| 按键 | SPEECH、CALL、MPAD、SCAN、TWIN PBT 按下、话筒 V/M |
| 字体 | 界面字体 Atkinson Hyperlegible 目前只有 Regular 字重 |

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

## 安装

**先备份电台**：主 flash 和两颗 EEPROM，EEPROM 里是这台电台的校准数据。安装只改主
flash 的 bootstrap，通过电台自带的固件升级功能写入；升级时断电的话，电台只能靠 flash
编程器和备份救回来。详细步骤、恢复原厂的方法和出问题时怎么办，见
[安装手册](docs/install.zh.md)。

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
- `docs/card.md`：SD 卡上的程序和 remote mode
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
