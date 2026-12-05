# rts_link

rts_link 是用 C++ 重新实现的 DAPLink 调试器固件，核心目标是**可移植**：
同一份 dap 核心代码，换一个 probe 就能从 ESP32 跑到 STM32，换一个 usb 就能换掉 USB 协议栈。

## 功能范围

- CMSIS-DAP v2 调试器（WinUSB bulk，HID 作为回退）
- WebUSB：浏览器免安装访问调试器
- CDC 虚拟串口：透传目标 UART
- 脱机烧录：解析 FLM 烧写算法，不依赖主机即可烧写目标芯片
- RTT Viewer：经后台内存访问实时读写目标 RTT 通道

## 软件分层

依赖单向、自上而下，每层只认识下一层的抽象接口（对应 C++ 抽象类 `UsbTransport` / `Dap` / `Probe`）：

```text
usb    传输层  收发原始报文：CMSIS-DAP v2 / HID / CDC / WebUSB
  ↓
dap    核心层  CMSIS-DAP 命令解析、SWD/JTAG 时序组装、DP/AP 访问、FLM 烧写、RTT 内存读写
  ↓
probe  硬件层  SWCLK/SWDIO 电平与采样、复位、延时、UART、时间戳
```

| 层 | 职责 | 移植方式 |
| --- | --- | --- |
| usb | 只搬运报文，不解析协议 | 换协议栈（CherryUSB / TinyUSB / ST USB / libusb）只改这一层 |
| dap | DAPLink 的全部逻辑，与平台无关 | 不需要改 |
| probe | 引脚级时序与片上外设 | 新平台、新板子只实现一个 probe |

## 目录结构

```text
components/rts_link/
├── main.cpp              ESP32 应用入口（app_main）
├── src/                  可移植核心
│   ├── dap.cpp           CMSIS-DAP 命令引擎
│   ├── dap.h
│   ├── dap_config.h
│   ├── dap_protocol.h
│   ├── probe.h           硬件抽象接口
│   └── usb_transport.h   USB 传输抽象接口
└── port/esp32/           移植层（换平台只改这里）
    ├── probe_esp32.*     GPIO 位翻转 SWD
    └── usb_cherryusb.*   CherryUSB 实现 CMSIS-DAP v2
```

## 其他模块

这些模块与平台无关，只依赖 `Dap` 或 `Probe` 的接口，可单独做单元测试：

- `flm/elf`：FLM 烧写算法与 ELF 文件解析
- `hex`：Intel HEX 文件解析
- `rtt`：RTT 控制块定位与通道读写（通过 dap 的内存访问实现）
- `uart`：串口抽象接口，由 probe 提供；CDC 直接把它挂到 USB 端点，不经过 dap

## 移植约定

- 新增芯片 / 板卡：只新增一个 `Probe` 实现
- 更换 USB 协议栈：只新增一个 `UsbTransport` 实现
- PC 端联调：`UsbTransport` 用 libusb，`Probe` 用假实现或经 GDB Remote 对接 J-Link，便于无硬件跑单元测试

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

反汇编上直跑路径已经只剩 ~16 条指令/bit，但实测仍要 26 周期（108 ns）——**一次 GPIO 写约 6~8 周期**，每 bit 至少 3 次写（数据 + 两个时钟沿），所以约 10 MHz 就是 ESP32-S3 GPIO 位翻转的物理上限。要继续提速只能换波形发生方式：

1. 硬件外设产生 SWD 波形：ESP32-S3 的 SPI 半双工 3-wire、RMT 或 LCD_CAM + DMA，可做到 10~25 MHz，但 ACK/turnaround 的时序逻辑要重写。
2. 块传输流水线化：当前读操作是「发地址 -> 读结果」两段，改成 posted read（发下一字的请求时再去读上一字），读吞吐还能再提高接近一倍。