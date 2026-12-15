# Open705 — Icom IC-705 开源固件

[English](README.en.md) · **[安装手册](docs/install.zh.md)** · [支持这个项目](#支持这个项目)

Icom IC-705 的开源固件：ARM 主程序、自己的 SHARC DSP 程序、自己的 FPGA 设计，以及模拟和数字语音模式。
它从 SD 卡启动；电台的原厂固件原封不动，不插卡时照常启动。

这是独立项目，与 Icom 无关，不由 Icom 制作、支持或认可。在你的电台上使用，风险自负。

<p align="center">
  <img src="docs/images/screen-wfm.png" width="320" alt="FM 广播和频谱">
  <img src="docs/images/screen-mode.png" width="320" alt="模式选择">
  <img src="docs/images/screen-menu.png" width="320" alt="菜单">
</p>

## 原厂没有的功能

- **WFM 的 RDS**：顶行显示电台名和滚动文字（歌名等）
- **0–32 MHz 宽频谱**：一屏看完整个 HF，宽度在 SPAN 弹窗里任意设（原厂最多 ±500 kHz）
- **200–400 MHz 接收**（只收不发）
- **更多数字语音模式**：DMR、YSF、P25、NXDN（4800/9600）和 M17 收发（原厂只有 D-STAR）
- **电台自己的网页**：在浏览器里看屏幕、听接收音频、点触摸屏、按键、转旋钮、用控制台，
  不用装软件；另有 TCP 端口 7050 的命令行
- **SET > Battery 页**：充电状态、电池电压、充放电电流、外接电源的电压、电流和类型
- **REF Adjust 对着 WWV 或 CHU 自动校准**参考振荡器
- **USB 命令行**：不拔卡就能更新程序、截屏、看日志、模拟按键和触摸
- **全部开源**：ARM 程序、SHARC DSP 程序和 FPGA 设计都能自己改、自己编译

以上 RDS 和宽频谱需要我们自己的 FPGA（卡上放 `FPGATEST.BIN`，见下面）。

## 功能

- 接收：SSB、CW、RTTY、AM、FM、WFM 广播，带滤波器、AGC、NB、NR、陷波、
  前置放大/衰减和频谱显示；200–400 MHz 也能收（原厂不开放这一段），只收不发
- WFM 的 RDS：在顶行显示电台名和滚动文字（歌名等），SET > Function > RDS 可关；
  需要我们自己的 FPGA（原厂 FPGA 不给 RDS 所在的 57 kHz）
- 原厂样式的表头：一根梳状条，上面 S 刻度，下面一行点一下切换 Po、SWR、ALC、COMP、VD、ID；
  放大频谱时有原厂那样的小表头（S/Po 等）
- 数字语音收发：D-STAR、DMR、YSF、P25、NXDN（4800/9600）和 M17，声码器在 ARM 上运行
- 发射：FM、SSB、AM 和各数字模式，HF 到 50 MHz 和 144/430 MHz
  （测试期间接假负载、小功率；SSB/AM 见“尚未实现”）
- **我们自己的 FPGA**（`fpga/`，测试中）：HF 接收、WFM（给 SHARC 192 kHz 的复合信号，RDS 就从这里来）、
  频谱、发射（HF、50 MHz 和 V/UHF，功率和原厂相当）都已在电台上跑通。频谱最宽能看
  0–32 MHz 整个 HF（原厂最多 ±500 kHz），SPAN 弹窗里可以任意设宽度。
  卡上放 `FPGATEST.BIN` 就用我们的 FPGA 启动；起不来时自动换回原厂的 `FPGA.BIN`，电台总能开机
- 蓝牙耳机音频和 PTT
- Wi-Fi：电台自己的网页（端口 80），在浏览器里看屏幕、听接收音频、点触摸屏、按键、转旋钮、
  用控制台；也可以通过 TCP 端口 7050 用命令行。网络设置在卡上的 `WIFI.TXT` 里，
  或者在 SET > WLAN Set 里改（见 `docs/card.md`）
- GPS：接收机、GPS 页面（卫星图、网格、位置），状态栏的时钟用 GPS 时间，
  加上 SET > Time Set 里设的时区
- 开机时也能充电（和原厂一样），RX/TX 和 CHARGE 指示灯；SET > Battery 页显示充电状态、
  电池电压、充电和放电电流、外接电源的电压、电流和类型
- 参考振荡器校准（SET > Function > REF Adjust，用 WWV 或 CHU）；从 EEPROM 读取接收校准
- 触摸界面（LVGL）、主旋钮、按键和各旋钮

## 启动过程

1. `hook/` 在你自己的官方固件包（`705E140.dat`）里给 loader 打补丁，用电台自带的
   固件升级功能安装。重新安装官方固件包即可去掉。
2. 装好补丁后，短按 POWER 开机，如果 SD 卡上有 `\IC-705\BOOT.BIN`，就启动它
   （`src/boot`）；按住 POWER 开机则启动原厂固件。见 `docs/card.md`。
3. `BOOT.BIN` 启动 `\IC-705\APP.BIN`（`src/app`）；如果 USB 接着电脑，则停在
   remote mode，由 `tools/ic705_update.py` 通过 USB 串口发送新程序。
4. `APP.BIN` 加载 FPGA：卡上有 `FPGATEST.BIN`（我们的设计）就用它，否则或失败时用 `FPGA.BIN`
   （原厂的）；再从 `DSPPROG.BIN` 加载 SHARC。

## 尚未实现

目前还缺的功能，菜单和按键里点到会显示 "not yet"：

- **蓝牙配对**：还不能在 Open705 里配对新设备。以前在原厂固件里配对过的耳机可以直接用：
  开机后自动连接，音频和 PTT 都正常。
- **Wi-Fi**：网页还不能发射（话筒、PTT），也不能长按按键；没有 CI-V over LAN，
  原厂的 RS-BA1 和 Icom 的 app 都连不上。
- **发射**：FM 和数字模式能用；HF、28、50 MHz 和 V/UHF 都在假负载上小功率测过（10% 约 1.0–1.2 W）。
  SSB（USB/LSB）和 AM 的基本链路已经通了，
  还缺：功率控制和 ALC（RF POWER 10% 以上出功率是否跟设置走没验证过）、
  话筒增益校准、COMP（语音压缩）、TBW（发射带宽，现在固定 300–2700 Hz）、AM 过调制保护。
  CW 和 RTTY 只会在按住 PTT 时发一个载波：没有电键和自动键，RTTY 没有 FSK。
- **SET 菜单**：有 Function（只有 REF Adjust）、Time Set、WLAN Set 和我们加的 Battery，
  其他各组还没有。
- **菜单功能**：AUDIO、VOICE、METER、SWR、MEMORY、SCAN、MPAD、RECORD、DV MEMORY、CS、
  DV A-RPLY、DV GW、PICTURE、DTMF、PRESET。
- **按键**：SPEECH、CALL、MPAD、SCAN、TWIN PBT 按下、话筒的 V/M。
- **CI-V 控制**、**给电脑用的 USB 音频**：都还没有。USB 目前只用来更新程序和命令行。
- **WFM 立体声**：要我们的 FPGA 给的复合信号，SHARC 端还没做（RDS 已经有了）。
- **粗体字**：界面文字用 Atkinson Hyperlegible，目前只有 Regular，粗体的地方暂时也是 Regular。

## 开发计划

比"尚未实现"更大的工作：

- **让我们的 FPGA 成为默认**（`docs/fpga/PLAN.md`，第 10–13 步）：现在要在卡上放
  `FPGATEST.BIN` 才用它。还要做完：所有波段的接收检查、发射的谐波和杂散对照原厂、
  然后 `FPGA.BIN` 就换成我们的，原厂的留作按键切换。之后可以做 WFM 立体声、
  连续不断的宽频谱、第二接收机。
- **自己的副 CPU 固件**（STM32L051，管锁相环、按键、背光）：原厂程序的规格和升级协议已经整理好
  （`docs/ic705/SUBCPU.md`、`SUBCPU_UPDATE.md`），`src/sub/` 里是我们程序的框架，
  不动 Icom 的 8 KB 引导程序，所以坏了也能重新刷。还没有装到电台上。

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
