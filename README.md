# rts_link

rts_link 是用 C++ 重新实现的 DAPLink 调试器固件，核心目标是**可移植**：
同一份 dap 核心代码，换一个 probe 就能从 ESP32 跑到 STM32，换一个 usb 就能换掉 USB 协议栈。

## 功能范围

- CMSIS-DAP v2 调试器（WinUSB bulk，HID 作为回退）
- WebUSB：浏览器免安装访问调试器
- CDC 虚拟串口控制台：跑 PikaPython 解释器，可在线敲脚本
- 脱机烧录：解析 FLM 烧写算法，不依赖主机即可烧写目标芯片
- RTT Viewer：经后台内存访问实时读写目标 RTT 通道

## 软件分层

依赖单向、自上而下，每层只认识下一层的接口（USB 层直接调用 `Dap`，`Dap` 只依赖 `Probe`）：

```text
usb    传输层  收发原始报文：CMSIS-DAP v2 / HID / CDC / WebUSB
  ↓
dap    核心层  CMSIS-DAP 命令解析、SWD 控制命令、DP/AP 访问、FLM 烧写、RTT 内存读写
  ↓
probe  接口层  可移植 SWD 协议逻辑 + 硬件 IO 抽象（SWCLK/SWDIO、复位、延时、时间戳）
```

| 层 | 职责 | 移植方式 |
| --- | --- | --- |
| usb | 只搬运报文，不解析协议 | 换协议栈（CherryUSB / TinyUSB / ST USB / libusb）只改这一层 |
| dap | DAPLink 的全部逻辑，与平台无关 | 不需要改 |
| probe | 基类实现 SWD 序列/传输；平台实现引脚 IO 与片上外设 | 新平台、新板子实现 Probe 的硬件 IO 虚接口 |

`Probe` 基类用非虚方法实现 SWJ 序列、SWD 序列与 SWD transfer；端口只需实现 SWCLK 输出、SWDIO 输出/方向/采样、每半周期延时等硬件操作。当前 ESP32 固件启用 GPIO bit-bang 后端。

脱机烧录（脚本里调 `flash()`）走另一条路径，不经过 usb 层：`Flasher → SwdHost → Probe`。
`Probe` 同时提供独占租用：CMSIS-DAP 与 `SwdHost` 在各自会话期间互斥访问同一个 probe；未取得租用的一方不能初始化、释放或驱动 SWD 线路。

## 目录结构

```text
main/                     IDF 应用组件，只做组装
├── main.cpp              ESP32 应用入口（app_main）
├── iic_master/           板载 I2C 主机总线（触摸控制器 + PCA9557）
├── pca9557/              PCA9557 扩展器：LCD_CS / PA_EN / DVP_PWDN
├── lvgl_port/            显示与触摸移植层（ST7789 + FT5x06，LVGL 9）
│   └── lvgl_port.c       lvel_port_init() / lvel_port_start_tick()：LCD、触摸、LVGL、周期回调
└── pikapython/
    └── pika_flasher_support.*  脚本里的 flash/flminfo/elfinfo/targetinfo/memtest/clock
main_ref/                 旧的应用，仅供参考、不参与编译（后续删除）

components/rts_link/
├── dap/                  可移植核心
│   ├── dap.cpp           CMSIS-DAP 命令引擎
│   ├── dap.h
│   ├── dap_config.h
│   ├── dap_protocol.h
│   ├── debug_cm.h        Cortex-M 调试寄存器常量（自写，避免抄 Apache-2.0 头文件）
│   └── swdhost.*         调试口访问层：只依赖 Probe，脱机烧录用
├── flasher/              脱机烧录
│   ├── flasher.*         擦除 / 编程 / 校验 / 复位流程
│   ├── firmware_image.*  HEX / ELF 固件读取（ELF 流式读取）
│   ├── flm.*             Keil FLM 算法解析
│   ├── elf.*             ELF 文件解析
│   └── hex.*             Intel HEX 文件解析
├── portable/             平台无关接口
│   ├── probe.h           Probe 接口与 SWD 协议实现
│   └── probe.cpp
├── port/esp32/           移植层（换平台只改这里）
│   ├── probe_esp32.*       GPIO bit-bang 硬件 IO 实现
│   ├── usb_cherryusb.*     CherryUSB 实现 CMSIS-DAP v2 + CDC 控制台
│   ├── rts_link_task.*     rts_link 移植入口：rts_link_start_task()（probe + DAP + USB + 任务）
│   ├── cdc_console.h       CDC 控制台收发接口（读/写/DTR）
│   └── cdc_console_hooks.c CDC 的 LINE_CODING / DTR 类请求（必须用 C 编译）
└── test/swdhost/         SwdHost 单元测试（Unity，PC 与设备同一份代码）
    ├── test_swdhost.cpp          假目标用例
    ├── test_fake_swd_target.h    模拟 DP / MEM-AP / SCS
    ├── test_swdhost_support.h
    ├── test_swdhost_device.cpp   真机用例 + hosttest() 命令
    └── CMakeLists.txt            PC 端独立工程

components/python/
├── CMakeLists.txt        本工程的薄包装（不动上游文件）
├── pika_config.h         PikaPython 配置
└── pikapython/           上游 v1.14.0 原样保留，不手工修改
    ├── requestment.txt   版本钉子（pikascript-core / PikaStdLib / time）
    ├── main.py           启动时执行的脚本（决定哪些模块被编译进固件）
    ├── pikascript-core/  v1.14.0 内核
    ├── pikascript-api/   pikaPackage 生成的绑定
    └── pikascript-lib/   PikaStdLib / time 的 C 实现
```

## 两种位翻转实现（互不影响的独立文件）

写引脚的方式用 `menuconfig → RTS-Link → SWD waveform generator` 选择，`sdkconfig` 里对应 `CONFIG_RTS_LINK_SWD_IMPL_BITBANG` / `CONFIG_RTS_LINK_SWD_IMPL_DEDIC`。两套实现各自是完整的 `.h/.cpp`（协议代码刻意重复），改一套不会碰到另一套；只有 `main.cpp` 按配置决定实例化哪一个（日志里会打印 `gpio-bitbang` 或 `dedicated-gpio`）。

| 实现 | 文件 | 写引脚方式 | 实测 SWCLK | 状态 |
| --- | --- | --- | --- | --- |
| `BITBANG`（默认） | `probe_esp32.*` | `GPIO.out_w1ts / out_w1tc`（APB 总线 + `memw`） | ~9-10 MHz | pyOCD 1/4/8/24 MHz、整片擦除 + 编程、Keil 下载全部通过 |
| `DEDIC` | `probe_esp32_dedic.*` | dedicated GPIO：`ee.wr_mask_gpio_out`（CPU 单指令） | ~9-10 MHz（**没有更快**） | 同样通过上述全部验证 |

### dedicated GPIO 的实测结论

反汇编确认 `DEDIC` 版本已经没有 `memw`、也没有每次写的基址重载（每 bit 3 条 `ee.wr_mask_gpio_out` + 位运算，约 16 条指令），但 **SWCLK 上限没有变化**：每 bit 仍是约 26 个周期。也就是说 ESP32-S3 上这块的瓶颈是"每 bit 的固定指令数 + I/O 写指令延迟"，换 GPIO 写通道并不能突破 ~10 MHz。

要明显更快只能在更快的核 / 更便宜的单周期 GPIO 上做（RP2040 的 SIO 寄存器、STM32 的 BSRR），或者用 PARLIO 这类硬件并行总线（ESP32-S31 有，S3 没有）。

### 实现要点（dedicated GPIO）

- 通道：`dedic_gpio_new_bundle()` 绑定 `{SWCLK, SWDIO}`，S3 每核 8 出 / 8 入通道；拿到 `*_offset` 后换成通道位（`1 << offset`），协议代码只把这串 mask 交回给 `wire_hi/wire_lo`。
- 写指令：`ee.wr_mask_gpio_out value, mask`（**操作数顺序是 value 在前**，写反了只会置位不会清零）。
- 读：`ee.get_gpio_in` 一次拿到 8 个输入通道，输入通道偏移可能和输出不同，所以 `swdio_in_mask_` 单独保存。
- **释放 SWDIO 必须用 `gpio_output_disable()`**：矩阵路由时引脚 OE 由外设提供，直接清 `GPIO_ENABLE` 位不会变成高阻；驱动 API 会顺带把 `oen_sel` 归零。重新驱动时只置 `GPIO_ENABLE` 位，**不能**调 `gpio_output_enable()`（它会把引脚路由回普通 GPIO，dedicated 通道就断了）。

## 其他模块

这些模块与平台无关，只依赖 `SwdHost`、`Dap` 或 `Probe` 的接口，可单独做单元测试：

- `flasher/flm`、`flasher/elf`、`flasher/hex`：FLM 烧写算法与固件文件解析
- `rtt`：RTT 控制块定位与通道读写（通过 dap 的内存访问实现）
- `uart`：串口抽象接口，由 probe 提供（目标 UART 透传尚未接入）

## 调试口访问层（SwdHost）与脱机烧录

`Dap` 是给主机用的 CMSIS-DAP 命令引擎，要按 USB 报文组织请求；脱机烧录不需要报文，只需要能访问调试口的薄层，因此单独抽出 `SwdHost`（`dap/swdhost.*`）。它**只依赖 `Probe`**，所以同一份代码既能在固件里被脚本调用，也能在 PC 上用假目标跑单元测试。

```text
Flasher ──→ SwdHost ──→ Probe ──→ SWCLK / SWDIO
   │            ↑
   └── FLM 算法 ┘  （把算法 blob 上传到目标 RAM，再驱动它擦/写 Flash）
```

`SwdHost` 负责：会话建立（线复位 → JTAG→SWD → 读 IDCODE → DP 上电 → 清 sticky error）、时钟与 SWD 配置、DP/AP 访问（SELECT 缓存、AP 写后读 RDBUFF 收尾）、`halt`/`resume`/`wait_halted`、core 寄存器读写、32 位与流式内存读写（非对齐首尾做读改写）。
`connect()` 会先申请 `Probe` 的独占租用，成功后再初始化硬件；如果 CMSIS-DAP 正持有 probe，会返回 `HostStatus::Busy`。时钟和 SWD 配置可在连接前设定，并在取得租用后应用。`disconnect()` 只释放当前 `SwdHost` 自己持有的 probe。

烧录前通过 `DEMCR.VC_CORERESET` + `SYSRESETREQ` 做 reset-and-halt，让核心停在复位向量、不运行目标应用（也就不启动应用里的看门狗）；没有接 nRESET 线的板卡同样有效。事件结束（包括失败/取消）会尝试 `UnInit`、复位并恢复运行。最后一页的填充值取自 FLM 的 `valEmpty`，算法超时取 `FlashDevice` 声明值与下限的较大值。

烧录流程的校验阶段**优先用 FLM 自带的 `Verify()`**（Keil `FlashOS.h` 里的可选入口，参数 `Verify(adr, sz, buf)`，返回 0 表示一致）：它由芯片自己的算法读回，能覆盖 ECC、读回特殊行为等情况。只有 FLM 没有导出 `Verify` 时才回退成「经调试口读回再逐字节比较」。`flminfo()` 会在控制台写明这个 FLM 有没有 `Verify`，`flash()` 期间 UART 日志也会写明实际用的路径：

```text
# 控制台：flminfo() 的一行
  Verify      0x20000301 (flash() calls the algorithm)
# 或
  Verify      none (flash() compares read-back)

# UART 日志：flash() 期间
flasher: verify: flash algorithm Verify()
# 或
flasher: verify: read-back compare (FLM has no Verify)
```

> **MEM-AP 的 1 KiB 窗口**：TAR 自增只翻转 bit[9:2]，burst 一旦跨过 1 KiB 边界就会**回卷到窗口开头**，后面的字会盖掉块首的字。`write_memory` / `read_memory` 因此按窗口切片，每到边界重新写一次 TAR。1032 字节的 FLM blob 正好跨边界，是最早暴露这个问题的用例（块尾的两个 0 字把开头的 trampoline 覆盖掉）。

### 脚本命令

CDC 控制台（PikaPython REPL）里可直接用，**结果直接打印在控制台上**（UART 日志里保留逐步的执行痕迹，用于排障）：

| 命令 | 作用 |
| --- | --- |
| `targetinfo()` | 连一次 SWD，打印 IDCODE / CPUID / DHCSR / CTRL-STAT（不 halt，先证明链路通） |
| `flminfo('文件.FLM')` | 解析 FLM：设备名、算法入口、页大小、扇区表、有没有 `Verify` |
| `elfinfo('文件.elf')` | 打印 ELF 里要烧写的区段 |
| `flash('FLM', '固件')` | 擦除 → 编程 → 校验 → 复位运行；固件支持 `.hex` / `.elf` |
| `memtest(addr, size)` | 目标 RAM 读写回环测试 |
| `clock(hz)` | 调整 `flash()` 使用的 SWCLK（默认 1 MHz） |

`flash()` 的返回值：`0` 成功；`-1` 流程失败（看打印出的 `phase=/error=`）；`-2` 参数为空；`-3` 第 1 个参数不是可用的 `.FLM`；`-4` 第 2 个参数不是可用的固件文件。

实测（PY32F040 + `PY32F040xx_64.FLM`，1 MHz SWCLK）：

```text
>>> flash('/sdcard/firmware/PY32F040xx_64.FLM', '/sdcard/firmware/SmartGlassFilm.hex')
flash ok: phase=completed error=none progress=100% elapsed=2062 ms
0
```

### SD 卡文件

`ls(path)` 列目录：目录带 `<dir>`，文件带字节数，最后一行是总数；其余是 `exists/isdir/isfile/remove/rename/mkdir/rmdir`。读写文件内容直接用 PikaPython 自带的 `open()`：

```python
>>> ls('/sdcard/firmware')
  PY32F040xx_64.FLM                        18548 B
  SmartGlassFilm.hex                       34370 B
ls: 2 entries, 52918 B total

>>> f = open('/sdcard/firmware/SmartGlassFilm.hex','r')
>>> print(f.readline())
:020000040800F2
>>> print(f.read(16))
:10000000500C002
>>> f.close()
```

> 大文件不要 `read()` 整块读：hex/elf 动辄几十 KB，会撑爆解释器的堆。用 `readline()` 或 `read(n)` 一段段看。

> 这个芯片在 5 MHz 下 DP 能读、AP 访问会 FAULT，所以 `flash()` 默认 1 MHz；要提速用 `clock()` 逐步试。


## 显示与触摸（LVGL 9）

`main/lvgl_port/` 是屏幕的移植层，来源是旧工程 `main_ref/lvgl_helper.c`，按 ESP-IDF v6.1.1 重写：

- 面板：320×240 ST7789，SPI3（SCLK 41 / MOSI 40 / DC 39），没有独立 RST/CS——CS 接在 PCA9557 的 IO0 上；
- 背光：GPIO42，低电平点亮；
- 触摸：FT5x06，I2C 地址由 `ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG()` 给出；
- LVGL 9.5 + esp_lvgl_port 2.9.2，双缓冲、`buff_dma`、`swap_bytes`，缓冲区 = 320×50 像素。

I2C 总线和扩展器单独成模块，`lvgl_port` 只做显示：

| 模块 | 内容 |
| --- | --- |
| `main/iic_master/` | 主机总线 `iic_master_init()` / `iic_master_get_bus()`：I2C0，SDA 1 / SCL 2 @400 kHz |
| `main/pca9557/` | `pca9557_init()` / `pca9557_set_output_state(mask, level)`，IO0=LCD_CS、IO1=PA_EN、IO2=DVP_PWDN |

```text
esp_err_t lvel_port_init(void);   // I2C → PCA9557 → LCD → 触摸 → LVGL
```

只有这一个入口。名字不是 `lvgl_port_init` 是因为那个符号属于 esp_lvgl_port 组件（重复定义会链接失败）。初始化完成后用 esp_lvgl_port 自带的互斥：

```cpp
ESP_ERROR_CHECK(lvel_port_init());

lvgl_port_lock(0);
ui_init();                 // 生成好的 UI，或用 lv_* 自己建界面
lvgl_port_unlock();
```

在 `app_main` 里启用（目前**没有**调用，屏幕保持关闭）。

相对 `main_ref` 的改动，都是为了 v6.1：

| 旧工程 | 现在 |
| --- | --- |
| `driver/i2c.h` 风格总线 + 自定义 `driver_iic.c` | 只用 `driver/i2c_master.h`（v6 已无旧 I2C 驱动），总线在 `main/iic_master/`、扩展器在 `main/pca9557/` |
| `esp_lcd_panel_vendor.h` 取 ST7789 | 直接 `#include "esp_lcd_panel_st7789.h"` |
| 依赖 `driver` 伞组件 | v6 拆分，`main/CMakeLists.txt` 显式 `REQUIRES esp_lcd esp_driver_gpio esp_driver_i2c esp_driver_spi` |
| LVGL 8/9 条件编译 | 只保留 LVGL 9 字段（`color_format` / `swap_bytes`） |

依赖在 `main/idf_component.yml`（lvgl 9.5.0、esp_lvgl_port 2.9.2、esp_lcd_touch 1.2.1、esp_lcd_touch_ft5x06 1.1.1）。没人调用 `lvel_port_init()` 时，链接器不会把 LVGL 拉进镜像，所以先接上不会让固件变大或变慢，只是首次编译会多花时间。

## 单元测试

`test/swdhost/` 用 Unity 写（IDF 自带），**同一份源码跑在两个地方**：

- **PC**：不接硬件，全部跑在假目标上；另有 `rts_link_parser_tests` 直接解析 `components/rts_link/test/` 里的 FLM/HEX 文件。

  ```powershell
  cmake -S components/rts_link/test/swdhost -B build/swdhost_tests -G Ninja `
        -DUNITY_DIR="$env:IDF_PATH/components/unity"
  cmake --build build/swdhost_tests
  build/swdhost_tests/swd_host_tests.exe       # SwdHost / DAP 假目标用例
  build/swdhost_tests/rts_link_parser_tests.exe # FLM / ELF / HEX 解析用例
  # 或 ctest --test-dir build/swdhost_tests --output-on-failure
  ```

- **设备**：需要先打开 `menuconfig → RTS-Link → Build the SwdHost fake + hardware self-test (hosttest())`（`CONFIG_RTS_LINK_SWDHOST_SELFTEST`），编译后在控制台执行 `hosttest()`，先跑同一批假目标用例，再用真实目标跑 9 个硬件用例（halt/resume、core 寄存器、跨 1 KiB 窗口的 1032 字节 RAM 往返、重连等），最后一行是结论：

  ```text
  hosttest: fake=0 hardware=0 failure(s) -> PASS
  ```

新增硬件用例写在 `test_swdhost_device.cpp` 并加进 `RUN_TEST` 列表；设备端用例在 PC 侧编译时被 `SWDHOST_TEST_NO_MAIN` 排除。测试 pattern 不要用 256 字节周期的序列——那会让「跨窗口回卷」看起来像正确的（1024 是 256 的整数倍）。

## GitHub Actions 构建与发布

推送代码或创建 Pull Request 时，GitHub Actions 会使用 ESP-IDF v6.1.1 为 ESP32-S3 编译固件。推送任意 tag 时，编译成功后会自动创建同名 GitHub Release，并附上 OTA 升级文件 `rts-link.upgrade`、合并烧录镜像 `rts-link.bin`，以及以上一个 Release 的 `rts-link.upgrade` 为基准生成的差分补丁 `rts-link-delta-from-<base tag>.patch`（由 `tools/make_delta_patch.py` 调用 `detools` 生成）。

## 在线固件升级

主界面的“固件升级”入口会查询 GitHub 最新 Release；确认后可升级，或在版本相同时重新安装以便测试。设备优先使用与当前版本匹配的差分补丁 `rts-link-delta-from-v<当前版本>.patch`（`espressif/esp_delta_ota`）：先校验补丁头中的 magic 与当前运行分区的 SHA-256，再边下载边将补丁还原并写入备用 OTA 分区；没有匹配补丁或差分升级失败时自动回退到完整包 `rts-link.upgrade`。完整包使用 HTTPS 下载，将 OTA 与 HTTP 接收缓冲区设为 32 KiB 并使用 PSRAM（合计约占用 64 KiB），页面显示下载进度，校验通过后自动重启并启动新固件。Wi-Fi 关闭省电模式以避免低功耗对网络性能的影响（功耗会增加）；凭据保存在 NVS，重启后会自动连接。新固件首次启动正常后会确认升级，异常重启则由 bootloader 回滚。

差分升级需要当前固件本身已包含 `esp_delta_ota` 支持，因此升级到首个支持差分的版本仍需完整包，之后的版本才能使用补丁。补丁只对生成它的基准版本有效（CI 目前只生成上一个 Release 到当前版本的补丁），并且要求当前运行分区与基准 Release 资产逐字节一致；其他版本或本地自行编译的同版本固件会回退到完整包。

串口日志会在升级开始时记录 Wi‑Fi RSSI、信道和省电模式。完整包升级的 `OTA timing chunk` 会逐块记录 `receive-phase`（HTTP 数据到达事件前的耗时）和 `post-receive`（数据到达后至 OTA 调用返回的耗时，主要包含 Flash 写入）；这些是用于定位瓶颈的近似值。`OTA timing summary` 汇总完整包各阶段耗时，差分升级则输出 `Delta OTA summary`（补丁字节数、总耗时和结果）。

OTA 使用双应用分区。首次启用此功能必须通过 USB 完整烧录一次（包含新的分区表和 bootloader）；之后才可在线升级。

## 脚本控制台（PikaPython + CDC）

固件把 USB 做成复合设备：接口 0/1 是 CMSIS-DAP（WinUSB），接口 2/3 是 CDC-ACM。主机上会多出一个串口（Windows 显示为“USB 串行设备 (COMx)”），打开它就是一个 PikaPython REPL。

- 打开端口（DTR 有效）后才启动解释器，所以开机 banner 和 `>>>` 提示符不会丢。
- REPL 跑在独立任务（core 1，优先级 2，16 KB 栈），`app_main` 里的 `g_usb.poll()` 完全不受影响：脚本里写 `while True: pass` 死循环时，pyOCD / Keil 仍然能正常下载调试（已实测）。
- 行编辑完全交给 PikaPython 自带的 `pikaPythonShell()`：回显、退格、历史、Tab、方向键、`:` 块、超长行提示都是它负责的，平台层只负责从 CDC 取字节。
- 编译开关：`menuconfig → RTS-Link → PikaPython REPL on a CDC-ACM serial port`（`CONFIG_RTS_LINK_CONSOLE_ENABLE`，默认开）。关掉后 USB 描述符里不再有 CDC 接口，也不再编译 REPL 任务（解释器本身仍会为界面功能链接）。
- 控制台内置 `version()`：打印 `PikaPython v1.14.0 (2026/07/18 17:18:19)` 并返回 `'1.14.0'`；`help('modules')` 列出已编译进固件的模块。这两个命令里，`version()` 是启动时用 `class_defineMethod()` 挂到根对象上的（PikaPython 没有脚本可见的版本接口，生成出来的绑定表也不能改）。

### 平台层

PikaPython 只要求实现一组 `pika_platform_*`，控制台这部分全部集中在 `main/pikapython/pika_shell_support.c` 一个翻译单元里，和 PikaPython 官方 ESP32 例子同构：读一个字节、写一个字节，其余交给内核。

| 函数 | 实现 |
| --- | --- |
| `pika_platform_getchar` | 阻塞读 CDC 一个字节（100 ms 超时轮询，顺带补发问候语） |
| `pika_platform_putchar` | 写 CDC 一个字节 |
| `pika_platform_printf` | 覆盖 Pika 默认的逐字符输出：一次 `vsnprintf`（`PIKA_SPRINTF_BUFF_SIZE`）后整条写出去，并给孤立的 `\n` 补 `\r` |
| `pika_platform_clear` | ANSI 清屏（Pika 默认实现是"删存档 + 复位"，不能用） |
| `pika_platform_get_tick` / `sleep_ms` / `thread_delay` | `esp_timer` + FreeRTOS，在 `pika_support.c` |
| `pika_platform_reboot` | `esp_restart`，在 `pika_support.c` |

行编辑、历史、Tab、方向键、`:` 块都由 `pikaPythonShell()` 负责；`input()` 走 `pika_platform_getchar`，`pika_platform_repl_recv` / `getchar_nonblocking` 直接用 `PikaPlatform.c` 的弱默认实现（前者就是循环调用 `getchar`），本工程不再重复实现。

放在同一个文件里是刻意的：`PikaPlatform.c` 里的默认实现都是 weak 符号，如果强符号所在的目标文件没有被任何东西引用，链接器压根不会把它拉进来。`app_main` 调 `pika_shell_start()` 就保证了这个目标文件一定被链接。

CDC 的数据面在 `usb_cherryusb.cpp`（中断里收包进 StreamBuffer，发送侧带信号量做流控并补 ZLP），类请求在 `cdc_console_hooks.c`——它必须用 C 编译，因为 `usb_cdc.h` 里的 `} __PACKED;` 写法过不了 C++ 编译器。

### 升级 PikaPython

`components/python/pikapython/` 下的上游文件不手工修改，升级只需三步：

1. 改 `pikapython/requestment.txt` 里的版本号（例如 `pikascript-core==v1.15.0`）；
2. 用 PikaPython 发行包里 `bsp/esp32/components/PikaPython/` 的 `pikaPackage.exe`（连同同目录的 `rust-msc-latest-win10.exe`）在该目录执行一次，它会重写 `pikascript-core/`、`pikascript-api/`、`pikascript-lib/`；
3. `idf.py build`。

> `pikascript-core/` 是包服务器上的 `pikascript-core` 包，内容就是 release 的 `src/`（本项目用的 v1.14.0 已逐文件比对：46 个文件与官方 zip 内的 `src/` 完全相同）。`main.py` 里 `import` 了哪些模块，就只有哪些模块被编译进固件——想加模块（比如 `math`）就同时在 `requestment.txt` 加版本、在 `main.py` 里 import。

### 已知限制

- 脚本死循环会一直占用 core 1（DAP 不受影响），只能复位设备才能拿回控制台。
- 目前没有给脚本开放目标芯片访问接口（只能算数和用 `time`）；后续可以加一个 `rts` 模块，把 `mem.read32 / write32`、`flash.program` 暴露给脚本。

## 界面 actions 与板级外设

`main/actions/` 下的界面动作运行在 LVGL 任务中；应用层驱动与网络放在 `main/driver/`、`main/network/`、`main/sdcard/`，不依赖 `rts_link` 核心内部实现。

- **WiFi**：`main/network/wifi_station.*` 负责 NVS / netif / event loop / STA 初始化，`action_wifi_setting.c` 调用 `wifi_station_set_new()`。WiFi 在 LVGL 显示缓冲分配之后再初始化（WiFi 驱动会占用大量内部 DMA 内存）。
- **天气**：`action_weather_view.c` 在独立任务里执行 HTTP 请求，解析 `now.code` 并用 `weather_img[]` 做范围检查；未连接 WiFi 时直接显示 `No WiFi`，不阻塞 LVGL 任务。
- **音乐**：`action_music.c` 通过 POSIX 目录 API 扫描 `/sdcard/music`（结合 `stat()` 判断文件类型，兼容 FAT `DT_UNKNOWN`），音频回调只更新状态和功放，LVGL 更新由 100 ms 定时器在 LVGL 线程里完成；`driver_audio_play.c` 只创建 TX I2S 通道并降低 DMA 缓冲占用，卸载时释放 codec / I2S / 音频任务资源。
- **文件浏览器**：LVGL 启用 `LV_USE_FILE_EXPLORER`、`LV_USE_GIF` 与 POSIX 文件系统驱动（盘符 `A:`），`action_explorer.c` 打开 `A:/sdcard`；在根目录选择 `..` 时返回主界面。
- **USB 磁盘**：`action_usb_disk.c` 通过 `main/driver/cherryUSB_msc.c` 临时将 USB 外设从 CMSIS-DAP/CDC 切换到 SD 卡大容量存储。进入前卸载 `/sdcard` FATFS 并重新以原始块模式初始化卡，退出时停止 MSC、重新挂载 `/sdcard` 并调用 `rts_link_usb_attach()` 恢复 DAP/CDC。
- **LVGL 显示缓冲**：`main/lvgl_helper.c` 使用 30 行双缓冲，在保证 SPI 刷屏的同时给 WiFi、音频 DMA 和任务栈留出内部 RAM。LVGL 堆额外补充 4 个 64 KB 的 PSRAM 池（用于 GIF 控件对象等动态分配），图像 draw buffer 走 `heap_caps` 分配（超过 64 KB 时优先 PSRAM，例如 320×240 GIF 解码缓冲）。

## 移植约定

- 新增芯片 / 板卡：只新增一个 `Probe` 实现
- 更换 USB 协议栈：只替换 `port/esp32/usb_cherryusb.*`，DAP 核心不感知 USB
- PC 端联调：USB 报文直接交给 `Dap::process_command()`，`Probe` 用假实现或经 GDB Remote 对接 J-Link，便于无硬件跑单元测试

## 速度评估

速度要分三个互相独立的指标看，混在一起会得出错误结论：

| 指标 | 含义 | 受限于 |
| --- | --- | --- |
| SWCLK 频率 | 线上时钟频率 | probe 位翻转循环 / 硬件外设 |
| 内存吞吐 | KiB/s（读、写分开） | SWD 协议开销 + USB 单命令延迟 |
| 单命令延迟 | 一次 DAP 命令的 USB 往返 | USB 调度、端点轮询 |

### 方法一：主机端差分法（推荐，无需改固件、无需仪器）

`DAP_SWJ_Sequence` 会连续输出 N 个 SWCLK，本身就是一段时钟。对同一时钟设置分别测 N1、N2 两种长度的耗时，USB 往返开销完全相同、相减即消掉：

```python
clk = (N2 - N1) / (t2 - t1)
```

注意不能用「测得的耗时 - 固定开销」去减：USB 写与设备处理会流水重叠，长命令的耗时里已经包含了主机开销，减出来会出现负值。

### 方法二：示波器 / 逻辑分析仪（权威）

抓 SWCLK 引脚（本板 GPIO10），主机侧发一条长 `DAP_SWJ_Sequence`（例如 0xFF x 256）让时钟连续输出，直接量周期。这是唯一能确认占空比、上升沿质量的办法。

### 方法三：端到端实测

用 pyOCD / Keil 读大块内存，按实际耗时换 KiB/s；这是用户真正感知到的速度。

## 当前实测（ESP32-S3 @240 MHz，GPIO 位翻转）

| 请求 SWCLK | 实测 SWCLK | 块读吞吐 |
| --- | --- | --- |
| 0.5 MHz | 0.52 MHz | — |
| 1 MHz | 0.8~0.95 MHz | 34 KiB/s |
| 2 MHz | 2.5 MHz | 56 KiB/s |
| 3 MHz | 2.7 MHz | 76 KiB/s |
| 4 MHz | 4.0 MHz | 99 KiB/s |
| 6 MHz | 9.2 MHz | 146 KiB/s |
| 8 MHz 及以上 | 9~10 MHz（饱和） | 155 KiB/s（饱和） |

结论：

- 可用区间 **100 kHz ~ 10 MHz**；请求 8 MHz 以上只会停在 ~9-10 MHz，不必再调高。
- 5~6 MHz 之间有位翻转延时循环的量化台阶（4.5 MHz 请求约 4 MHz，6 MHz 请求直接跳到 9.2 MHz），要求精确时钟时请选 4 MHz 以下或 8 MHz 以上。
- 单命令 USB 往返约 **155~170 us**，所以小批量、多命令的场景（Keil 逐字擦写、逐点单步）主要瓶颈在 USB，不在时钟。
- 已在 1/4/8/12/24 MHz 请求下验证：pyOCD 读数据一致，12 MHz（实际 ~10 MHz）下整片擦除 + 编程 12 KiB + 校验通过（32.8 kB/s），Keil 下载连续多次通过。

现在每个半周期只做必要的工作：`bit_delay()`/`clock_cycle()`/`write_bit()`/`read_bit()` 全部 `always_inline`，掩码和延时值以参数形式传入（GPIO 写是总线屏障，任何从成员变量读的值在它前后都会被重新装载），`GPIO.out_w1ts/out_w1tc` 直写寄存器。

### 已经到达位翻转的墙

优化到 ~10 MHz 之后又试了三个方向，都没有超过这个上限，原因在 GPIO 写本身：

| 尝试 | 结果 | 原因 |
| --- | --- | --- |
| 用内联汇编去掉 `memw`（每 bit 少 4 条指令、3 次基址重载） | **4.35 MHz（更慢）** | 写缓冲积压，CPU 停顿比 `memw` 还久 |
| 用一次 `GPIO.out` 写同时更新 SWCLK+SWDIO（每 bit 3 次写降到 2 次） | 9.0 MHz（无收益） | 瓶颈不是指令数 |
| 用模板把"直跑"分支编译成零延时骨架 | 9.0 MHz（无收益） | 同上 |
| 改用 dedicated GPIO 单指令写引脚（见上文） | 9-10 MHz（无收益） | I/O 写指令延迟 ≈ APB 写延迟 |

反汇编上直跑路径已经只剩 ~16 条指令/bit，但实测仍要 26 周期（108 ns）——瓶颈是每 bit 的固定指令数加 I/O 写延迟，所以约 10 MHz 就是 ESP32-S3 GPIO 位翻转的实际上限。也试过 SPI 3-wire 半双工（S3 的 3-wire 数据线方向切换不受 `GPIO_ENABLE` 控制，未能跑通）；RMT 也不合适（一个通道只能驱动一个引脚，S3 又没有多通道同步启动）。要明显更快有两个方向：

1. 换平台：单周期 GPIO 的 MCU（RP2040 的 SIO / PIO、STM32 的 BSRR），或带 PARLIO 并行总线的 ESP32-S31。
2. 块传输流水线化：当前读操作是「发地址 -> 读结果」两段，改成 posted read（发下一字的请求时再去读上一字），读吞吐还能再提高接近一倍。

## AI 协作资源

- [`AGENTS.md`](AGENTS.md)：仓库级协作约束、项目边界与验证要求。
- [Copilot 指令](.agents/copilot-instructions.md)：Copilot 的简短入口说明。
- [SWD / 烧录 skill](.agents/skills/swdhost-test/SKILL.md)：SWD、烧录与相关测试工作流。
- [PikaPython 控制台 skill](.agents/skills/pika-console/SKILL.md)：控制台、REPL、绑定与升级工作流。