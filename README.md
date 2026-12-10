# MuseumGuard-F411

**基于 STM32 的展柜文物微动感知与双模式安防监测系统**（本科毕业设计）

主控 STM32F411CEU6 @ 96MHz，FreeRTOS 双模式（开馆 / 闭馆）安防监测：
MPU6050 200Hz 微动三级判据 + SHT30 微环境变化率 + HC-SR501 人体红外 + 干簧管开柜检测，
本地声光报警，ESP-01S（AT 固件）经 MQTT 上报遥测与报警，USART1 同步输出调试试数据。

**工程位置：`D:\Projects\MuseumGuard-F411`**（2026-12-02 从 C 盘搬到 D 盘，C 盘副本已清理）

---

## 1. 硬件与引脚

| 功能 | 引脚 | 说明 |
| --- | --- | --- |
| MPU6050 / SHT30 / SSD1306 | PB6(SCL) / PB7(SDA) | I2C1 400kHz，地址 0x68 / 0x44 / 0x3C |
| MPU6050 INT | PB5 | EXTI 双边沿，优先级 5 |
| HC-SR501 人体红外 | PA0 | **模块必须 5V 供电**，输出 3.3V 高电平 |
| 干簧管 | PA1 | 内部上拉，磁铁靠近拉低 |
| ESP-01S | PA2(TX) / PA3(RX) | USART2 115200，AT 固件 v2.2+ |
| 调试串口 | PA9(TX) / PA10(RX) | USART1 115200 |
| 有源蜂鸣器 | PB0 | **低电平触发**，默认输出高 |
| LED1 / LED2 | PA4 / PA5 | LED2 作报警指示，LED1 作心跳 |
| 模式键 | PA8 | 内部上拉，长按 3s 切换开馆/闭馆；短按 = 就地静音 |
| SWD | SWDIO / SWCLK / GND / 3V3 | ST-Link 4 线连接 |

> **供电注意**：ESP-01S 发射瞬时约 350mA，必须独立 AMS1117-3.3V + 470μF 电解电容，
> 不可与传感器共用一路 LDO。

---

## 2. 软件架构

```
Core/
  Inc/  main.h  FreeRTOSConfig.h  stm32f4xx_hal_conf.h  stm32f4xx_it.h
  Src/  main.c  stm32f4xx_it.c  stm32f4xx_hal_msp.c  system_stm32f4xx.c
Modules/
  Inc/  app_config.h  board.h
        bsp_sensors.h  bsp_hmi.h  bsp_net.h  bsp_debug.h
        app_monitor.h  app_alarm.h  app_net.h  app_log.h
  Src/  bsp_sensors.c  bsp_hmi.c  bsp_net.c  bsp_debug.c
        app_monitor.c  app_alarm.c  app_net.c  app_log.c
docs/   接线与联调.md  测试数据记录规范.md
data/   sessions/（实测日志）  exports/（解析结果）
tools/  record_serial.ps1（串口记录）  parse_telemetry.py（数据解析）
        mock_broker.py / mock_board.py / mock_demo.py（演示用极简 broker 与假板子）
        mqtt_mini.py（无依赖 MQTT 报文实现）
web/    上位机监控台.html（单页，双击即开）  README.md
Core/Inc/ font6x8.h（tools/gen_font.ps1 生成）
Drivers/   STM32F4xx_HAL_Driver / CMSIS（随 CubeF4 1.28.3）
Middlewares/Third_Party/FreeRTOS（原生 API + GCC Cortex-M4F 端口 + heap_4）
MDK-ARM/   MuseumGuard.uvprojx  startup_stm32f411xe.s
```

- **时基**：SysTick 归 FreeRTOS；HAL 时基用 **TIM10 1kHz**（F411 无 TIM6/TIM7）。
- **任务**：`monitor`（200Hz 采样判据 + FIFO 批量读取 + OLED/串口快照，prio 3）/ `alarm`（事件队列与状态机，prio 4）/ `net`（MQTT 上报与指令解析，prio 2）。报警/模式/遥测全部走发送队列，按键与报警不会被网络阻塞。
- **判据（初值，需上柜标定）**：J1 逐帧偏差 > 0.08g 且净持续 > 800ms（用每帧原始偏差累积，不是 1s 窗口峰值，单次敲击不会误判为持续）；J2 姿态偏移 > 0.05g；J3 10s 内 ≥5 次短事件；开馆态阈值统一乘 `OPEN_THRESHOLD_K`（2.0）。
- **声光策略**：报警保持 `ALARM_HOLD_MS`（120s）后自动复位，期间新事件重新计时；**短按 PA8 = 就地静音**（只关声光，不切模式、不写日志、监测继续），**长按 3s = 切模式**；云端 `mute` 等价于静音。
- **双模式**：INIT / OPEN / CLOSED，转换互锁 500ms，掉电默认 CLOSED（故障安全）；当前模式存 **RTC BKP0R**，复位/掉电后沿用。
- **微环境**：SHT30 2Hz 采样（带 CRC 校验），2min 滑窗最小二乘拟合 `dT/dt`、`dRH/dt`，超 2℃/min 或 8%/min 报警。
- **防误报**：PIR 上电预热 60s 内不报警；干簧管必须先检测到闭合（磁铁在位）才武装，没装磁铁不会误报。
- **通信**：MQTT 3.1.1，CONNECT 带 CONNACK 校验；遗嘱 `museum001/status` = `offline`（异常掉线时由 broker 代发）；遥测 `museum001/telem`（30s，QoS0）、报警 `museum001/alarm`（QoS1）、指令订阅 `museum001/cmd`、状态 `museum001/status`（QoS1 + retain）；QoS1 带 PUBACK 等待与 3s 重发（重发置 DUP），`+IPD` 流式解析支持跨包/粘包，指令 `open` / `closed` / `toggle` / `mute`。
- **掉电日志**：Flash 扇区 3（0x0800C000）环形记录 ≥128 条报警（24B/条，写满擦除重来）。
- **调试数据**：USART1 每秒输出一行 CSV 快照、每次报警输出一行事件，PC 端脚本自动落盘（详见 `data/README.md`）。

> 详细接线表、上电自检与逐项验证步骤见 [`docs/接线与联调.md`](docs/接线与联调.md)。

---

## 2.1 已实现功能（可直接烧写）

| 层 | 内容 | 状态 |
| --- | --- | --- |
| 传感器 | MPU6050 复位/±2g/200Hz/FIFO+INT；一次突发读多帧；SHT30 单次测量 | ✅ |
| 判据 | J1 峰值+持续、J2 滤波姿态偏移、J3 10s 事件计数、开馆 k 倍阈值 | ✅ |
| 微环境 | 2min 滑窗最小二乘 dT/dt、dRH/dt + 超限报警 | ✅ |
| 模式 | 双模式状态机、500ms 互锁、掉电保持、开馆态仅记录不声光 | ✅ |
| 本地 | 有源蜂鸣器低电平触发、双 LED、长按 3s 切模式、短按静音、120s 自动复位 | ✅ |
| 显示 | SSD1306 帧缓冲 + 6x8 字库，状态页实时刷新 | ✅ |
| 网络 | AT 联网 + MQTT CONNECT/SUBSCRIBE/PUBLISH(QoS1 重发) + `+IPD` 指令 | ✅ |
| 存储 | Flash 报警环形日志、RTC BKP 模式保存 | ✅ |
| 调试 | USART1 1Hz CSV 快照 + 报警事件行，整数缩放避开浮点打印 | ✅ |
| 待做 | 上柜阈值标定、干簧管/磁铁机械安装、云端页面 | ⏳ |

---

## 2.2 调试数据留档（论文用）

所有实测数据统一落盘，方便后面做阈值标定与效果分析。

```powershell
# 1) 插上 USB-TTL 到 PA9/PA10，先开记录再上电
powershell -ExecutionPolicy Bypass -File tools\record_serial.ps1 -Port COM5 -Note "T2_敲击标定"

# 2) 停止后解析成 CSV + 摘要
python tools\parse_telemetry.py
```

- 原始日志：`data\sessions\<时间戳>_<备注>.log`（每行带 PC 时间戳，便于算响应时延）
- 解析结果：`data\exports\*_snapshot.csv`、`*_events.csv`、`*_摘要.md`
- 测试矩阵与论文指标口径：`docs\测试数据记录规范.md`
- 串口 CSV 列定义：`data\README.md`


---

## 3. 编译

首次克隆后，先拉取第三方库（HAL / CMSIS / FreeRTOS，来自本机 STM32Cube F4 固件包，不入库）：

```powershell
powershell -ExecutionPolicy Bypass -File tools\setup_drivers.ps1
```

环境：Keil MDK 5.37 + `Keil.STM32F4xx_DFP.2.17.1`（AC6 编译器）。

```text
打开 MDK-ARM\MuseumGuard.uvprojx -> Build (F7)
生成物：MDK-ARM\Objects\MuseumGuard.axf / .hex
```

命令行编译：

```powershell
& 'D:\Keil_v5\CORE\UV4\UV4.exe' -b MDK-ARM\MuseumGuard.uvprojx -j0 -o build.log
```

当前状态：编译 **0 Error / 0 Warning**，Code 28456B / RO 1444B / RW 52B / ZI 30892B（含 24KB 堆）。

改完代码顺手跑一遍静态一致性检查（固件 CSV 列、事件枚举、MQTT 标志位、Flash 扇区等是否与文档/解析脚本同步）：

```powershell
python tools\check_consistency.py     # 22 项，全 PASS 再提交
```

---

## 4. 路线图

- [x] 工程骨架 + 三传感器驱动 + 三级判据 + 双模式状态机 + AT 网络层
- [x] MPU6050 FIFO 批量读取（200Hz 下逐帧读得动，I2C 占用低）
- [x] SHT30 2min 滑窗最小二乘拟合（替代原差分近似）
- [x] Flash 报警环形日志（≥128 条）+ RTC 备份寄存器模式掉电保持
- [x] MQTT QoS1 PUBACK 等待 + 3s 重发 + `+IPD` 云端指令
- [x] SSD1306 6x8 字库 + 帧缓冲 + 状态页
- [x] 干簧管 / PIR 20ms 轮询去抖，接入事件队列
- [ ] 阈值上柜标定（J1/J2/J3、开馆 k 系数）
- [ ] 干簧管支路联调（磁铁、亚克力柜最后采购）
- [ ] 云端可视化页面（选做）

---

## 5. 提交约定

```text
git add -A
git commit -m "feat: xxx"
git push
```

远端：`https://github.com/zhaoiale/museum-guard-f411.git`

> 实测数据也要提交：`git add data/sessions/xxx.log` 单独一次 commit，
> 提交信息写清测试项（如 `data: T2 敲击标定原始日志`）。
> 第三方库（Drivers/、Middlewares/）已在 `.gitignore` 中，靠 `tools/setup_drivers.ps1` 还原。
