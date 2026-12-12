# Open705 — Icom IC-705 开源固件

[English](README.en.md) · **[安装手册](docs/install.zh.md)** · [支持这个项目](#支持这个项目)

Icom IC-705 的开源固件：ARM 主程序、自己的 SHARC DSP 程序，以及模拟和数字语音模式。
它从 SD 卡启动；电台的原厂固件原封不动，不插卡时照常启动。

这是独立项目，与 Icom 无关，不由 Icom 制作、支持或认可。在你的电台上使用，风险自负。

<p align="center">
  <img src="docs/images/screen-wfm.png" width="320" alt="FM 广播和频谱">
  <img src="docs/images/screen-mode.png" width="320" alt="模式选择">
  <img src="docs/images/screen-menu.png" width="320" alt="菜单">
</p>

## 功能

- 接收：SSB、CW、RTTY、AM、FM、WFM 广播，带滤波器、AGC、NB、NR、陷波、
  前置放大/衰减、频谱显示和 S 表
- 数字语音收发：D-STAR、DMR、YSF、P25、NXDN（4800/9600）和 M17，声码器在 ARM 上运行
- 发射：FM、SSB、AM 和各数字模式（测试期间接假负载、小功率；SSB/AM 见“尚未实现”）
- 蓝牙耳机音频和 PTT
- 触摸界面（LVGL）、主旋钮、按键和各旋钮

## 启动过程

1. `hook/` 在你自己的官方固件包（`705E140.dat`）里给 loader 打补丁，用电台自带的
   固件升级功能安装。重新安装官方固件包即可去掉。
2. 装好补丁后，短按 POWER 开机，如果 SD 卡上有 `\IC-705\BOOT.BIN`，就启动它
   （`src/boot`）；按住 POWER 开机则启动原厂固件。见 `docs/card.md`。
3. `BOOT.BIN` 启动 `\IC-705\APP.BIN`（`src/app`）；如果 USB 接着电脑，则停在
   remote mode，由 `tools/ic705_update.py` 通过 USB 串口发送新程序。
4. `APP.BIN` 从卡上的 `FPGA.BIN` 加载 FPGA，从 `DSPPROG.BIN` 加载 SHARC。

## 尚未实现

目前还缺的功能，菜单和按键里点到会显示 "not yet"：

- **蓝牙配对**：还不能在 Open705 里配对新设备。以前在原厂固件里配对过的耳机可以直接用：
  开机后自动连接，音频和 PTT 都正常。
- **Wi-Fi（WLAN）**：完全没有，包括网络远程控制。
- **发射**：FM 和数字模式能用。SSB（USB/LSB）和 AM 的基本链路已经通了，但只在 V/UHF 上小功率测过，
  还缺：功率控制和 ALC（RF POWER 10% 以上出功率是否跟设置走没验证过）、HF 上实际发射、
  话筒增益校准、COMP（语音压缩）、TBW（发射带宽，现在固定 300–2700 Hz）、AM 过调制保护。
  CW 和 RTTY 只会在按住 PTT 时发一个载波：没有电键和自动键，RTTY 没有 FSK。
- **SET 菜单**：各组设置都还没有。
- **菜单功能**：AUDIO、VOICE、METER、SWR、MEMORY、SCAN、MPAD、RECORD、DV MEMORY、CS、
  DV A-RPLY、DV GW、PICTURE、GPS、DTMF、PRESET。
- **按键**：SPEECH、CALL、MPAD、SCAN、TWIN PBT 按下、话筒的 V/M。
- **GPS**、**CI-V 控制**、**给电脑用的 USB 音频**：都还没有。USB 目前只用来更新程序。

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
| `src/dsp/` | SHARC 程序 `DSPPROG.BIN` |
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
