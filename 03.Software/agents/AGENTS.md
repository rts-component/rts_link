# rts_mz — AI 协作指南

仓库是「文档驱动 + 单一固件目录」的布局：`01.DevelopLog` ~ `09.Docs`（仓库根下）是分类目录，
目前多为 `todo` 占位；**真正的代码只在 `03.Software/`**，本文件所在目录就是它的 `agents/`。
改代码前先读上一级的 `README.md`。

## 必读顺序

1. [`../README.md`](../README.md) — 分层模型、目录、脚本命令、实测数据、已知限制。
2. [`project-notes.md`](project-notes.md) — 当前/最近一次调查的结论与复现。
3. 需要背景时再看仓库根的 `02.Specification/`、`05.Protocol/`、`09.Docs/`（多为占位，先确认有内容）。

## 代码地图（路径相对 `03.Software/`）

| 位置 | 内容 |
| --- | --- |
| `main/` | IDF 应用组件，只做组装：`main.cpp`（`app_main`）、`sdcard/`、`pikapython/`（脚本绑定 + Pika 平台层）、`lvgl_port/`（ST7789 + FT5x06 的 LVGL 9 移植）、`iic_master/`（I2C 主机总线）、`pca9557/`（I/O 扩展器） |
| `components/rts_link/dap/` | 可移植核心：CMSIS-DAP 命令引擎、SWD/JTAG、`swdhost.*` |
| `components/rts_link/flasher/` | 脱机烧录：FLM 算法、ELF/HEX 解析、擦写校验流程 |
| `components/rts_link/portable/` | 抽象接口：`probe.h`、`usb_transport.h` |
| `components/rts_link/port/esp32/` | ESP32-S3 移植层（probe、CherryUSB、CDC 控制台） |
| `components/rts_link/test/swdhost/` | SwdHost 单元测试（Unity，PC 与设备同一份源码） |
| `components/python/` | PikaPython 薄包装 + `pika_config.h` |

## 硬约束（动之前先确认真的需要）

- `components/python/pikapython/**` 是上游 v1.14.0，逐文件与官方一致，**禁止手改**；升级流程见 README「升级 PikaPython」。
- `main_ref/**` 是停用的旧应用，不参与编译，不要往里加新功能。
- `build/`、`sdkconfig`、`dependencies.lock` 由构建生成，不要手工编辑。
- 新增芯片/板卡只增加一个 `Probe` 实现；更换 USB 协议栈只增加一个 `UsbTransport` 实现。
- 两套位翻转实现（`probe_esp32.*` / `probe_esp32_dedic.*`）刻意重复，改一套不要碰另一套，由 `main.cpp` 按 `CONFIG_RTS_LINK_SWD_IMPL_*` 选。
- 控制台用 Pika 自带的 `pikaPythonShell()`（回显、退格、历史、Tab、方向键、`:` 块都由它负责），平台层只负责从 CDC 取字节，不在这一层改写输入。

## 验证（按最小代价的顺序）

1. 任何编译期改动：`idf.py build`（ESP-IDF v6.1.1，target `esp32s3`；VS Code 里用 Build 任务亦可）。
2. 只动可移植逻辑：PC 单测
   ```powershell
   cmake -S components/rts_link/test/swdhost -B build/swdhost_tests -G Ninja `
         -DUNITY_DIR="$env:IDF_PATH/components/unity"
   cmake --build build/swdhost_tests
   build/swdhost_tests/swd_host_tests.exe
   ```
3. 动到 SwdHost / 烧录 / SWD 时序：设备控制台跑 `hosttest()`，最后一行必须是
   `hosttest: fake=0 hardware=0 failure(s) -> PASS`。
4. 动到控制台或脚本绑定：重新烧录后手动跑 `version()` 和目标命令（`flminfo()` / `flash()` / `memtest()`）。
5. 只改文档：不需要编译。

## 已知坑（细节见 README，别重复踩）

- MEM-AP 的 1 KiB 窗口：burst 跨过 TAR 窗口会回卷到窗口首；测试 pattern 不要用 256 字节周期。
- dedicated GPIO：释放 SWDIO 必须用 `gpio_output_disable()`，重新驱动不能调 `gpio_output_enable()`。
- 目标在 5 MHz 以上 DP 能读、AP 访问会 FAULT，所以 `flash()` 默认 1 MHz。
- 解释器堆很小：不要 `read()` 整个 hex/elf，用 `readline()` / `read(n)`。
- 控制台若报 `NameError: name ''/path'' is not defined`，且错误行是 `REF '/path'`，说明行首混进了不可见字节（Pika 把它当成了符号）；去查终端/传输侧，不是脚本问题。

## 工作方式

- 动手前先复述：要改哪些文件、受哪些约束、怎么验证；不确定就先问。
- 一次任务结束，把**结论 / 复现片段 / 下一步**写进本目录（当前调查写
  `project-notes.md`，新任务可另起文件并在 `README.md` 登记）。
- 「试过但不行、以及为什么」比「成功路径」更值钱，优先记录。
- 不做无关的重构；不为了让测试变绿而放宽断言。
