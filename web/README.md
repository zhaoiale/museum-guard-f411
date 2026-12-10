# 上位机监控台（单页）

`上位机监控台.html` 双击就能开，不联网、不装依赖，插图表的 canvas 和 MQTT 客户端都是页面里自己写的。

## 两种数据来源

| 模式 | 怎么进 | 用途 |
| --- | --- | --- |
| 模拟 | 打开即用，默认就是 | 没接 ESP-01S 时演示界面、录屏、截图 |
| 真机 | 「连接设置」填 broker 的 WebSocket 地址 → 连接 | 板子经 ESP-01S 连 MQTT 后看真实数据 |

模拟模式按固件的 JSON 格式产数据，2 秒一条（真机 30 秒一条），脚本走到第 13 秒会造一次 J1 振动报警，第 23 秒柜门、第 31 秒人体感应，用来演示报警链路。

## 真机要满足的前提

1. 板子只认 TCP 1883，网页只能走 WebSocket，所以 broker 必须额外开 WebSocket 监听：
   - EMQX：默认就在 `ws://<IP>:8083/mqtt`
   - mosquitto：配置文件加 `listener 8083` + `protocol websockets`
2. 电脑和板子连同一个热点（答辩现场用手机热点，别用学校 WiFi，Portal 认证会让 ESP 连不上）。
3. 主题前缀填固件里的 `MQTT_CLIENT_ID`，默认 `museum001`。

## 没接板子也能跑「真 MQTT 链路」

仓库里带了一个纯 Python 的极简 broker 和假板子，不需要装 EMQX / mosquitto：

```powershell
python tools\mock_demo.py          # broker(TCP 1883 + WS 8083) + 假板子，一条命令
python tools\mock_broker.py        # 只起 broker，接真板子时用这个
python tools\mock_board.py --host 127.0.0.1 --period 5   # 只跑假板子，连别人的 broker
```

起来之后在网页「连接设置」里填 `ws://127.0.0.1:8083/mqtt`，点连接——这时看到的数据是真的
过了一遍 MQTT 协议栈的，不是页面自己编的。假板子第 3 个周期会造一次 J1 报警，第 7 周期柜门、
第 9 周期人体感应，和页面内置模拟是同一套剧本。

`socket.error: 端口 1883 绑不上` 说明本机有别的程序占着，换 `--port 1884`（同时要改固件
`app_config.h` 的 `MQTT_PORT`，两边必须一致）。

## topic 对应关系

| topic | 方向 | 载荷 |
| --- | --- | --- |
| `museum001/telem` | 板 → 网页 | `{"t":14.0,"rh":56.7,"pk":0.012,"dc":0.003,"n":0,"mode":"CLOSED","alarm":0,"log":0}` |
| `museum001/alarm` | 板 → 网页 | `{"ev":1,"v":0.123,"lv":2,"ts":12345}` |
| `museum001/status` | 板 → 网页（retain） | `{"mode":"OPEN"}`，遗嘱为 `offline` |
| `museum001/cmd` | 网页 → 板 | `{"cmd":"open"}` / `"closed"` / `"toggle"` / `"mute"` |

## 注意

网页上 30 秒一条的数据只够演示「远程监控」。论文里的动作波形、误报率、响应延迟要拿串口 CSV 算：

```powershell
powershell -File tools\record_serial.ps1 -Port COM5 -Out data\sessions\T1
python tools\parse_telemetry.py data\sessions\T1
```
