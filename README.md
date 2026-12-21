# 指南者 STM32F103VET6 · FreeRTOS 7 任务 + LCD 触摸屏 + 计步器

野火“指南者”开发板（STM32F103VET6）综合实训：Keil5 + ARMCC V5 + 标准库 V3.5.0 + FreeRTOS V10.5.1，不用 TIM1~TIM8。

## 一、功能

- **7 个 FreeRTOS 任务**：CTRL(4) / UART(3) / KEY(3) / LED(2) / DHT11(2) / STEP(2) / LCD(2)
- **串口命令**（115200 8N1）：`1`=LED全亮 `2`=LED全灭 `3`=蜂鸣器响 `4`=蜂鸣器停 `0`=全停，`5`=步数+1 `6`=步数清零，其他字符原样回显
- **物理按键**：K1 翻转 LED 并记一步，K2 翻转蜂鸣器
- **温湿度**：DHT11（PE6）每 2 秒读一次，串口上报 `HUM:xx%RH TEMP:xxC`，同时给屏幕
- **计步器**：累计步数由 Task_STEP 维护，LCD 步数卡片显示 6 位数字，串口每次记步回显 `[STEP] n`；无需额外硬件（板上无加速度传感器，靠按键/触摸/串口手动计步）
- **LCD 仪表盘**：ILI9341 卡片式界面（ENV MONITOR 标题 + HUM/TEMP 大数字 + STEPS 步数 + 底部 TP 坐标 + 三个触摸按键）
- **触摸屏**：左键 LED 翻转、中键 BEEP 翻转、右键 STEP+ 记一步，走和物理按键相同的命令队列，按下反色高亮

## 二、接线（依据指南者原理图）

| 模块 | 引脚 |
|---|---|
| K1 / K2 | PA0 / PC13（高有效） |
| 有源蜂鸣器 | PA8（高电平响） |
| RGB 共阳 LED | PB5(蓝) / PB0(红) / PB1(绿)，低电平亮 |
| USART1 | TX=PA9 / RX=PA10（板载 CH340） |
| DHT11 | DATA(OUT)=PE6，3.3V + 4.7kΩ 上拉 |
| LCD ILI9341 | FSMC_NE1=PD7、RS(A16)=PD11、NWE=PD5、NOE=PD4、RST=PE1、BL=PD12(低亮)；D0~D15=PD14/PD15/PD0/PD1、PE7~PE15、PD8/PD9/PD10 |
| 触摸 XPT2046 | DCLK=PE0、DIN=PE2、DOUT=PE4、CS=PD13、PENIRQ=PE3（软件模拟 SPI） |

## 三、关键坑（改代码前务必看）

1. **FSMC 地址偏移是 `1<<17`（0x60020000）**：16 位总线时 A16 对应 HADDR[17]，写成 `1<<16` 会白屏。
2. **PD11 必须配 `GPIO_Mode_AF_PP`**：漏配则白屏无显示。
3. **工程必须含 `stm32f10x_fsmc.c`**：否则链接报 `L6218E Undefined symbol`、hex 不更新（本工程已加入 FWLB 分组）。
4. **背光低电平亮**：PD12 拉低=亮、拉高=灭，写反会“亮一下就灭”。
5. **改屏幕方向必须同步改 MADCTL 和 `bsp_touch.h` 的 `TOUCH_SWAP_XY`**，否则触摸坐标错位。
   - 方向速查：`0x08`=竖屏0°、`0x28`=逆时针90°（当前）、`0xE8`=顺时针90°、`0xC8`=180°
6. **FreeRTOS 接管 SysTick**：`xPortSysTickHandler` 映射为 `SysTick_Handler`，不要自己再写 SysTick 中断；定时一律用 `vTaskDelayUntil`。
7. **ISR 里只能发队列**：NVIC 抢占优先级设为 5（≥ `configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY`），才能安全调用 `xQueueSendFromISR`。
8. **本机 armcc 编译坑**：整函数 `__asm` 语法会崩溃，故 FreeRTOS 的 SVC/PendSV 汇编抽到 `portasm.s` 用 armasm 编译。

## 四、编译与烧录

- Keil 工程：`Project\RVMDK（uv4）\iSO-STM32.uvprojx`，已开启 HEX 输出，分组 STARTUP/CMSIS/FWLB/FreeRTOS/LCD/Touch/USER。
- **命令行构建**（UV4 命令行需管理员权限，可绕过）：用 armcc 逐文件编译后 armlink + fromelf，见工作日志。
- 固件输出：`Firmware\Hex_ZH.hex`（温湿度 6 任务版）、`Firmware\Hex_ZH_step.hex`（计步器 7 任务版，与 `Output\Hex_ZH_step.hex` 同一份，68533 字节）。
- 命令行构建脚本：`build_step_fw.py`（调 D:\Keil_v5\ARM\ARMCC\bin 下 armcc/armasm/armlink/fromelf，产物在 `build_step_obj\`）。
- 烧录：mcuisp / FlyMcu 选该 hex，115200，DTR 低复位 / RTS 高进 BootLoader，校验 + 编程后执行。

## 五、待验证（烧录后）

- 屏幕逆时针 90° 方向是否正确
- 触摸坐标是否对准（若偏移，改 `bsp_touch.c` 的 `TP_X_RAW_MIN/MAX`、`TP_Y_RAW_MIN/MAX` 校准值）
- 两个触摸按键是否生效
