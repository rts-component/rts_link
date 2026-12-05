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
