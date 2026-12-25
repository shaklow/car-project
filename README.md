# RT1064 模型性能基准

## 烧录与查看结果

- 已构建的 HEX 在 `project/build/model_bench/rt1064.hex`，调试符号在同目录的 `rt1064.axf`。这是工程现有 FlexSPI NOR 布局，烧录地址由 HEX 记录给出。
- 从源码构建时，在 VS Code EIDE 打开 `rt1064.code-workspace`，选择 `nor_sdram_zf_dtcm`。Keil 工程在 `project/mdk/rt1064.uvprojx`，IAR 工程在 `project/iar/rt1064.eww`。已生成的固件使用 Arm Compiler 6 和硬件浮点，`mine_bench.c` 与 `mine_planner.c` 以 `-O2` 编译。跨工具链比较耗时时请记录优化等级。
- VS Code EIDE 工程已切换为 Arm Toolchain for Embedded（ATfE 23.1.0，clang/lld + picolibc），工具链目录由 `rt1064.code-workspace` 中的 `EIDE.ARM.LLVM.InstallDirectory` 指定，链接脚本为 `project/atfe/rt1064_flexspi_nor.ld`，构建产物为 `rt1064.elf` 与 `rt1064.hex`。Keil 工程仍使用 AC6；`project/build/model_bench` 下的预构建产物仍为 AC6 生成。
- 调试串口使用 UART1，TX 为 **B12**，RX 为 **B13**。USB 转串口与板子共地，终端设为 **115200、8N1、无流控**。复位后自动跑一轮，发送字符 `b` 可复测。固件只初始化芯片、时钟和调试串口。
- 在构建宏中设 `MINE_MODEL_BENCH=0` 可关闭上电基准。

## EIDE 烧录方式

当前目标配置为 pyOCD，芯片为 `mimxrt1064`。板载 CMSIS-DAP 或 DAPLink 可以直接通过调试 USB 口烧录，外置探针则通过 SWD 连接。接好以后可先用 `pyocd list` 检查探针，再在 EIDE 选择 Build and Flash，或在工作区根目录烧录已生成的 HEX。[pyOCD 探针说明](https://pyocd.io/docs/debug_probes.html)

```bash
pyocd flash -t mimxrt1064 main_project/project/build/model_bench/rt1064.hex
```

若板子把原生 USB 接到接口并能进入 ROM Serial Downloader，可走 NXP 的 USB-HID 下载流程。使用哪一个接口、怎样进入下载模式，按手上板卡的手册确认。 [NXP RT1064 下载指南](https://docs.mcuxpresso.nxp.com/mcuxsdk/25.12.00/html/middleware/mcu_bootloader/docs/iMXRT1064_Manufacturing_User_Guide/topics/overview.html)

## OpenOCD 连接 RT1064

配置文件在 `project/openocd/rt1064-cmsis-dap.cfg`。使用逐飞 CMSIS-DAP V2、SWD、默认 1 MHz。配置里的调试端口仅监听本机。以下命令从工作区根目录运行。

```bash
openocd -f main_project/project/openocd/rt1064-cmsis-dap.cfg
```

可在 `-f` 前加 `-c "set RT1064_SWD_KHZ 500"` 调低 SWD 时钟，或加 `-c "set RT1064_DAP_SERIAL 探针序列号"` 选择一只探针。

用系统 OpenOCD 调试时，先用上面的 pyOCD 命令烧录，再打开同一版本固件的 AXF。另开终端运行 `arm-none-eabi-gdb main_project/project/build/model_bench/rt1064.axf`，再输入以下命令，让 Boot ROM 完成启动并在应用入口停下。已在运行的程序可直接用 `monitor halt` 暂停。 [NXP 社区讨论](https://community.nxp.com/t5/i-MX-RT-Crossover-MCUs/OpenOCD-with-iMXRT1050-imxRT1064/m-p/1080417)

```text
target extended-remote localhost:3333
monitor reset halt
thbreak Reset_Handler
continue
```

### 用 OpenOCD 烧录板内 Flash

`flash driver 'plugin' not found` 表示当前调用的 OpenOCD 缺少 Sysprogs 的 Flash 驱动支持。工作区已构建含该驱动的 Linux 版 OpenOCD，并配套放入 RT1064 的 `iMXRT1064_Internal_ROMAPI.elf` 算法。 [Sysprogs OpenOCD 源码](https://github.com/sysprogs/openocd/tree/6bb1477098889a29b8c53620763dacf1c61a0695) · [RT1064 算法 ELF](https://github.com/sysprogs/flash_drivers/blob/9b573382f7899da79b7a4c07633ebeabd51ff227/iMXRT1064_Internal_ROMAPI.elf)

从工作区根目录运行以下命令可以离线检查插件。输出应包含 `driver plugin`、`base 0x70000000` 和 `size 0x400000`。此检查无需连接板子。

```bash
ocd=main_project/project/build/openocd-sysprogs
"$ocd/bin/openocd" -s "$ocd/share/openocd/scripts" \
  -c "set RT1064_FLASH_PLUGIN {$ocd/iMXRT1064_Internal_ROMAPI.elf}" \
  -f main_project/project/openocd/rt1064-cmsis-dap.cfg \
  -c 'echo [flash list]' -c shutdown
```

接好 CMSIS-DAP 后，运行以下命令烧录模型基准固件、校验并复位。 [Sysprogs 烧录说明](https://visualgdb.com/tutorials/arm/imxrt/flash/)

```bash
ocd=main_project/project/build/openocd-sysprogs
"$ocd/bin/openocd" -s "$ocd/share/openocd/scripts" \
  -c "set RT1064_FLASH_PLUGIN {$ocd/iMXRT1064_Internal_ROMAPI.elf}" \
  -f main_project/project/openocd/rt1064-cmsis-dap.cfg \
  -c 'program main_project/project/build/model_bench/rt1064.hex verify reset exit'
```

若在 EIDE 选择 OpenOCD 烧录器，将 `EIDE.OpenOCD.ExePath` 指向上述 `bin/openocd` 的绝对路径。配置 Flash 时仍需在加载 `rt1064-cmsis-dap.cfg` 前设置 `RT1064_FLASH_PLUGIN`。 [EIDE 烧录配置](https://em-ide.com/docs/modules/flasher/)

## 串口输出

| 输出行 | 测量范围 |
|---|---|
| `empty` | 计时调用的开销 |
| `small_score_13`、`wide_score_13` | 分别用 small 排序、wide 混合打分并选出 13 个矿点候选中的首选 |
| `transit_score_3`、`supply_score_5`、`shield_score_1` | 每个战术模型自身的评分与选择，使用预制输入 |
| `wide_transit_supply_score` | 连续运行 wide、通行、补给三组评分 |
| `small_mineral_decision`、`wide_mineral_decision` | 对 17×11、6 个敌人的固定地图做单源寻路、生成 13 组特征、打分并选择矿点 |

串口先报核心频率、缓存配置、模型权重和静态工作区字节数。每项预热 8 次，再用 DWT 记录 100 次，输出最小、平均、P95、最大周期数及平均、最大微秒数。计时开销保留在结果中，串口输出和排序统计在计时区间外。最后的 `PASS benchmark fixture` 表示板端选择与仿真参考一致。

矿点地图取自仿真「深层交汇」种子 102。固件使用现有 SDRAM 执行区和 DTCM 工作区。该基准测固定输入的运行延迟，实车摄像头采集、串口通信和控制中断的并发开销需要另测。
