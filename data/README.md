# 调试数据留档说明

这个目录专门放"实测数据"，**不要放代码**。目的：写论文/答辩时能拿出真实的
原始数据做分析（阈值标定、误报率、响应时延、温漂曲线），而不是事后凭印象编。

## 目录约定

```
data/
  sessions/            每次上电测试一个文件，命名 20261203_1430_敲击标定.log
  exports/             parse_telemetry.py 生成的 CSV / 分析摘要
  README.md            本文件
```

## 数据从哪来（三条通道，任意一条就够写论文）

| 通道 | 触发方式 | 文件形式 | 用途 |
| --- | --- | --- | --- |
| **USART1 CSV** | 固件每秒自动输出 `D,` 行；每次报警输出 `E,` 行 | `sessions/*.log` | 采样曲线、判据触发时刻、事件时序 |
| MQTT JSON | `mosquitto_sub -t "museum001/#" -v` | `sessions/*.mqtt.log` | 云端上报完整性、QoS1 重发验证 |
| 手工记录 | `docs/测试数据记录规范.md` 里的表格 | `exports/手工记录.md` | 主观现象（声音、灯、屏幕）与结论 |

固件 CSV 表头（上电时自动打印，粘进日志即可）：

```
# D: ts_ms,mode(0=closed,1=open),j1,j2,j3,ax,ay,az,peak,shift,t100,rh100,dtdt100,drhdt100,n10,log_cnt,net_up,alarm
# E: ts_ms,ev,value_milli,level
```

- `ax/ay/az/peak/shift` 单位 **0.001g**（例：`120` = 0.120g）
- `t100` 单位 **0.01℃**（`2410` = 24.10℃），`rh100` 单位 **0.01%RH**
- `dtdt100` 单位 **0.01℃/min**，`drhdt100` 单位 **0.01%RH/min**
- `n10` = 10s 滑窗短事件数，`log_cnt` = Flash 日志条数，`net_up` = MQTT 在线，`alarm` = 声光报警中

## 命名规范

`YYYYMMDD_HHMM_测试项.log`，例：

- `20261203_1430_静态基线_闭馆.log`
- `20261203_1510_敲击标定_0.05g_0.08g.log`
- `20261204_0900_温湿度骤变_吹风.log`
- `20261204_1030_掉电保持_切OPEN再上电.log`

一个文件只对应一种工况，中途改接线/改阈值就换文件，别混在一起。

## 怎么采

```powershell
powershell -ExecutionPolicy Bypass -File tools\record_serial.ps1 -Port COM5
```

脚本会自动找可用的串口、按时间戳建文件、逐行带 PC 时间写入；`Ctrl+C` 结束。

## 怎么分析

```powershell
python tools\parse_telemetry.py --dir data\sessions
```

输出到 `data\exports\`：`*.csv`（整理后的逐秒数据 + 事件表）、`*_摘要.md`
（时长、模式时间轴、判据触发次数、峰值/均值、温湿度范围与最大变化率、事件清单）。

论文里需要的数字（误报次数、平均响应时间、峰值分布）都从这份摘要里取。
