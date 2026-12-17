# 在电台上安装 Open705

[English](install.md)

动手之前请先通读全文。安装的风险由你自己承担。

## 电台上会改动什么

只改 **bootstrap**，也就是电台主 flash 最前面的 64 KiB。钩子（`hook/`）
就放在这里，由电台自带的固件升级功能装进去，随一个打过补丁的官方固件包
一起写入。其余一概不动：

- 原厂固件仍留在 flash 里，开机时按住 POWER，或者卡槽里没有带 `BOOT.BIN`
  的卡，就照常启动原厂固件；
- Open705 的程序（`BOOT.BIN`、`APP.BIN`、`DSPPROG.BIN`、`FPGA.BIN`）
  只放在 SD 卡上；
- Open705 从不写电台的 flash 和 EEPROM。它只读 EEPROM，自己的设置存在卡上的
  `\IC-705\SETTINGS.BIN`。

真正有风险的是安装这一步。升级程序要重写 bootstrap，而 bootstrap 一旦损坏，
电台自己没有任何办法恢复。写入时断电，或者钩子在交出控制权之前出错，电台就
完全开不了机，只能拆机用 flash 编程器修复（见“电台完全开不了机”）。所以第一步
必须先备份。

## 1. 备份电台

装任何东西之前先备份。这些是电台自己的数据，有些在别处根本找不到：

| 内容 | 芯片 | 为什么要 |
|---|---|---|
| 主 flash，16 MiB（`IC704_ARM.bin`） | IS25LP128 | bootstrap 和固件：电台开不了机时，用编程器写回去的就是它 |
| EEPROM，2 × 128 KiB（`IC705_EEPROM.bin`、`IC706_EEPROM.bin`） | I²C EEPROM | 这台电台的校准数据（射频、触摸屏）和设置。任何 Icom 固件包里都没有 |
| DSP/FPGA flash，2 MiB（`IC553_DSP_FPGA.bin`） | IS25LP016D | 完整起见 |
| WLAN flash，4 MiB（`WLAN_FLASH.bin`） | Macronix SPI NOR | 完整起见；可能含 Wi-Fi 设置和 MAC 地址 |

用 [ic705-backup-firmware](https://github.com/Curium-3391/ic705-backup-firmware)
做备份：它把你的官方固件包改成一个备份固件，把五个芯片全部读到 SD 卡上，
读两遍，用 SHA-256 核对两遍是否一致，不写任何东西。写这份文档时它支持
`705J140.dat`（日版电台）；出口版（`705E140.dat`）需要先移植到该版本的地址。
按它的 README 操作，用它的 `tools/verify_b5_backup.py` 检查备份文件，然后重新
装回你的官方固件包。

另外再用原厂方式存一份设置：SET > SD Card > Save Setting。

备份不要只留在卡上，至少存两个地方。备份属于隐私：EEPROM 里是这台电台的
校准数据，WLAN flash 里可能有网络设置。不要公开。

## 2. 制作打过补丁的固件包 705SDB40.dat

**省事的做法：** 把 `705E140.dat` 放进 `firmware/`（见下面第 2 点），运行
`python3 build.py`（见 `README.md` 的“编译”）。它会完成这一步和下一步，编译器也自动下载，
卡上要用的文件全部放在 `build/card/IC-705/`。下面是它具体做了什么。

本仓库不含任何 Icom 固件。电台要安装的固件包，由你在自己的电脑上，用 Icom 的
官方固件包自己做出来。

需要 Linux、macOS 或 Windows 上的 WSL，装好 `arm-none-eabi-gcc`
（Debian、Ubuntu：`sudo apt install gcc-arm-none-eabi`）和 `python3`。
别的都不用：`decoder/` 里的解码器只用 Python 标准库。

1. 从 Icom 官网下载 IC-705 的官方固件，从下载包里取出 `705E140.dat`。
   `E` 是出口版（美国、欧洲等），`J` 是日版；必须和你电台正在跑的版本一致
   （SET > Others > Information > Version）。
2. 把它放到本仓库顶层的 `firmware/` 里。Git 忽略这个目录，所以它不会被提交：

   ```
   firmware/705E140.dat
   ```

3. 编译钩子并生成固件包：

   ```sh
   sh hook/build.sh firmware/705E140.dat
   ```

   这会编译钩子（`hook/hook.bin`，约 8 KB），并写出 `hook/705SDB40.dat`，
   大小和官方固件包相同。最后会打印一行，类似：

   ```
   705SDB40.dat: hook 8476 bytes, md5 45b0eccb..., sha256 f656f60a...
   ```

   （`SDB` 取 “SD boot”，`40` 表示它是从 1.40 固件做出来的。）

`build.sh` 调用的 `hook/make_dat.py` 会对你的固件包做这些事：

- 先核对固件包自带的 MD5，损坏的包直接拒绝；
- 解码固件包，核对其中的 bootstrap 是否与 1.40/1.41 的原厂 bootstrap 完全
  一致（按 MD5）。其他任何 bootstrap，比如已经打过补丁的包，一律拒绝；
- 在 bootstrap 里改三处，把钩子放进 `0x5000` 处的空闲区域。固件本体、
  DSP/FPGA 映像和包里其余部分都不动；
- 重新编码固件包并写入新的 MD5，然后再把结果解码一遍，核对里面的 bootstrap
  就是它要写的那个。

如果它报错停下，就不会写出任何固件包：这时什么都不要装。目前只用
`705E140.dat` 在真机上这样装过。

## 3. 编译卡上的程序

见 `README.md` 的“编译”。最后得到：

| 文件 | 来源 |
|---|---|
| `BOOT.BIN` | `src/build/BOOT.BIN` |
| `APP.BIN` | `src/build/app/APP.BIN` |
| `DSPPROG.BIN` | `src/build/dsp/DSPPROG.BIN` |
| `FPGA.BIN` | 你的官方固件包，见下文 |

### FPGA.BIN

FPGA 的 bitstream 是 Icom 的，Open705 原样使用。它不在本仓库里，要从同一个
官方固件包里取出来：

```sh
python3 decoder/ic705_decode.py firmware/705E140.dat /tmp/dec
python3 tools/dsp_split.py /tmp/dec/dsp.image.bin /tmp/card
```

1. `ic705_decode.py` 把整个固件包解码到 `/tmp/dec`。其中的 `dsp.image.bin`
   有 2 MiB，就是升级程序写进电台 DSP/FPGA flash（IC553）的映像。
2. `dsp_split.py` 从这个映像里切出两个程序，并打印：

   ```
   DSPPROG.BIN  tag 30601120, 144348 bytes
   FPGA.BIN     tag 30001010, 348812 bytes
   ```

   （这是 `705E140.dat` 的数字。）

只把 `/tmp/card/FPGA.BIN` 拷到卡上。旁边那个 `DSPPROG.BIN` 是 Icom 自己的
SHARC 程序，不是 Open705 的：卡上要用 `src/build/dsp/DSPPROG.BIN`。

第 1 步备份出来的 `IC553_DSP_FPGA.bin` 是从电台上直接读出的同一个 2 MiB 映像，
`dsp_split.py` 也能用它。

这两个文件都是 Icom 的代码：不要放进仓库，也不要转给别人。`/tmp/dec` 用完
可以删掉。

## 4. 准备 SD 卡

在一张 FAT32 卡上放：

```
\IC-705\BOOT.BIN
\IC-705\APP.BIN
\IC-705\DSPPROG.BIN
\IC-705\FPGA.BIN
\IC-705\Firmware\705SDB40.dat     打过补丁的固件包，放在升级程序找的位置
\IC-705\Firmware\705E140.dat      官方固件包，用来装回原厂
```

## 5. 安装钩子

1. 电池充满，或者接稳定的直流电源。升级过程中不要碰电台。
2. SET > SD Card > Firmware Update，选 `705SDB40.dat`，确认。电台写入固件包，
   然后重启进入原厂固件。
3. 关机。短按 POWER 开机：Open705 从卡上启动。
4. 关机。按住 POWER 开机不放：原厂固件启动。现在就试一次，确认退路是通的。

此后：

| 开机时 | 启动的是 |
|---|---|
| 短按，卡上有有效的 `BOOT.BIN` | Open705 |
| 按住 POWER 0.5 秒 | 原厂固件 |
| 没有卡，或没有有效的 `BOOT.BIN` | 原厂固件 |

**用过原厂固件之后，注意线缆。** 如果上一次运行的是原厂固件，关机时插着
外接直流电源或 USB 线，那么下次开机即使短按，进的也还是原厂固件。原因是
有外部供电时原厂固件不会彻底关机，下次开机就不经过钩子。要进 Open705，
先拔掉直流电源和 USB 线这两根线，再关机、短按开机。

如果上一次运行的是 Open705，就不用管这些：它不管插没插线都会彻底关机，
下次短按照样进 Open705。

## 6. 更新 Open705

新版本只改卡上的文件。拷到 `\IC-705` 即可，或者不拔卡，直接通过 USB 发过去：

```sh
python3 tools/ic705_update.py src/build/app/APP.BIN --boot
python3 tools/ic705_update.py --run
```

（见 `docs/card.md` 的 remote mode。）电台的 flash 不会再被改动。

电台连上 Wi-Fi 之后（MENU > SET > WLAN Set，或在 USB 控制台输入 `wifi join
SSID 密码`），也可以不接线，通过网络更新：`--host` 填电台的名字 `ic705.local`
（mDNS；`WIFI.TXT` 里的 `NAME`），或 WLAN Set 页面上显示的地址，`--restart` 让新的
`APP.BIN` 立即启动。

```sh
python3 tools/ic705_update.py --host ic705.local src/build/app/APP.BIN --restart
```

如果 `WIFI.TXT` 里设了 `CONSOLE_PASSWORD`，再加上 `--password`。

用浏览器打开 `http://ic705.local/`，就是电台自己的网页：按 IC-705 前面板排布，有实时更新的
屏幕（用鼠标点击、拖动即触摸，滚轮转主旋钮）、按键和旋钮（拖动或滚轮旋转，单击按下）、
接收音频（喇叭格栅里的 AUDIO），下方是控制台（先显示日志，之后可像 USB 一样输入命令）。

在 `WIFI.TXT` 中设 `TCI=ON`（或在控制台输入 `wifi tci on`）后，支持 TCI 的软件可通过
`ws://ic705.local:40001/` 连接电台：读取和设置频率、模式，读取 S 表，接收音频。仅接收，
任何发射类命令都会被拒绝。TCI 没有密码，同一网络中的任何人都能调台和收听；在不信任的网络上请保持关闭。
在电脑上检查：

```sh
python3 tools/tci_rxcap.py --host ic705.local --seconds 10 rx.wav
```

## 恢复原厂

用 SET > SD Card > Firmware Update 安装官方固件包（`705E140.dat`，或 Icom 更新的
版本）。它会把原厂 bootstrap 写回去，钩子随之消失。以后装任何官方升级也是同样效果。

## 出了问题怎么办

| 现象 | 处理 |
|---|---|
| Open705 崩溃或卡死 | 它会自己回到 `BOOT.BIN` 的 remote mode，并显示原因。用 `--run` 发一个修好的 `APP.BIN`，或者按住 POWER 开机进原厂固件 |
| Open705 关不了机 | 按住 POWER 1 秒；还不行就拔电池 |
| 卡插着，短按开机却进了原厂固件 | 上次运行的是原厂固件，关机时插着直流电源或 USB 线。拔掉这两根线，再短按开机（见第 5 步） |
| Open705 启动了，但现在想用原厂 | 按住 POWER 开机，或者把卡拔掉 |
| 原厂固件工作不正常 | 重新安装官方固件包 |
| 设置或校准不对 | Open705 不写 EEPROM。先用 SET > SD Card > Load Setting 载入你存的设置。校准数据只能用编程器把 `IC705_EEPROM.bin` 和 `IC706_EEPROM.bin` 写回两颗 EEPROM 芯片（尚未实际做过） |
| 电台完全开不了机：有卡没卡、按不按 POWER 都一样 | 见下文 |

### 电台完全开不了机

bootstrap 坏了：安装被中断，或者钩子在启动任何东西之前就出错。这时没有任何
固件在运行，升级程序也用不了。

1. 拆开电台，在主板上找到主 flash：IS25LP128（SOIC-8）。
2. 用 SPI flash 编程器（3.3 V）把备份里的 `IC704_ARM.bin` 写进去。用测试夹
   在板上直接写时，可能需要让 CPU 保持在复位状态；否则就把芯片拆下来写。
3. 电台恢复到做备份时的样子。想回原厂的话，再装一次官方固件包。

JTAG，或者 RZ/A1H 的启动模式引脚，也是可行的途径。以上这些方法目前都还没有
在电台上用到或试过。

想知道钩子为什么没有启动卡上的程序，可以编译诊断版钩子
（`DIAG=1 sh hook/build.sh firmware/705E140.dat`，得到 `705SDB4D.dat`）：
它会用 POWER 灯闪出原因，然后启动原厂固件（见 `hook/README.md`）。
