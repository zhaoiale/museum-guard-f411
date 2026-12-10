#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""静态一致性检查：防止"固件格式"与"PC 端解析"悄悄漂移。

不替代上板测试，只拦截这类回归：
  1. MQTT CONNECT 必须带 Will Flag（否则带遗嘱字段会被 broker 判协议错误）
  2. 遥测 JSON 不允许出现 %.f / 直接 (int)(x-(int)x) 式小数拼接
  3. 串口 D 行字段数 == parse_telemetry.py 的 D_COLS 长度
  4. 事件枚举 app_alarm.h 与解析脚本 EV_NAMES 一一对应
  5. app_config.h 的 topic/client id 与 README、解析脚本一致
  6. Flash 日志扇区地址与注释、容量一致（128 条 × 24B ≤ 16KB）

用法：python tools/check_consistency.py     （在工程根目录执行）
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = []


def rd(rel):
    with open(os.path.join(ROOT, rel), "r", encoding="utf-8", errors="ignore") as fh:
        return fh.read()


def strip_comments(src):
    """去掉 /* */ 与 // 注释，避免注释里的 %f 之类被误判成格式串"""
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


def check(name, ok, detail=""):
    print("[{}] {} {}".format("PASS" if ok else "FAIL", name, detail))
    if not ok:
        fails.append(name)


net = rd("Modules/Src/app_net.c")
cfg = rd("Modules/Inc/app_config.h")
alarm_h = rd("Modules/Inc/app_alarm.h")
log_c = rd("Modules/Src/app_log.c")
dbg = rd("Modules/Src/bsp_debug.c")
parser = rd("tools/parse_telemetry.py")
readme = rd("README.md")

# 1) CONNECT：Will Flag(bit2) 必须置位，因为报文里拼了 will topic/message
m = re.search(r"buf\[pos\+\+\]\s*=\s*(0x[0-9A-Fa-f]+);\s*/\*[^*]*Will Flag", net)
check("MQTT CONNECT 带 Will Flag", m is not None and int(m.group(1), 16) & 0x04 != 0,
      m.group(1) if m else "未找到带 Will Flag 注释的 connect flags")
check("CONNACK 校验存在", "0x20u" in net and "ack[3]" in net)

# 2) 遥测 JSON：不允许旧的截断式小数拼接
check("遥测 JSON 不用截断式小数拼接", "(int)((temp_c - (int)temp_c)" not in net)
check("遥测 JSON 负数有符号位处理", '(t10 < 0) ? "-"' in net)
check("OLED 不使用 %f", "%f" not in strip_comments(rd("Modules/Src/app_monitor.c")))
check("报警 JSON 不使用 %f", "%f" not in strip_comments(net))

# 3) D 行字段数与解析器一致
cols_m = re.search(r"D_COLS\s*=\s*\[(.*?)\]", parser, re.S)
d_cols = re.findall(r'"(\w+)"', cols_m.group(1)) if cols_m else []
sig = re.search(r"void DBG_Sample\((.*?)\)", dbg, re.S)
params = re.findall(r"(?:uint32_t|int)\s+(\w+)", sig.group(1)) if sig else []
check("D 行字段数 == 解析器列数", len(params) == len(d_cols),
      "固件 {} 列 / 解析器 {} 列".format(len(params), len(d_cols)))
check("D 行字段顺序一致", params == d_cols,
      "" if params == d_cols else "固件:{} 解析器:{}".format(params, d_cols))

# 4) 事件枚举映射一致
ev_block = re.search(r"typedef enum \{(.*?)\}\s*app_evt_id_t", alarm_h, re.S)
evs = re.findall(r"\b(EV_[A-Z0-9_]+)\b", ev_block.group(1)) if ev_block else []
evs = [e for e in evs if e != "EV_"]
map_block = re.search(r"EV_NAMES\s*=\s*\{(.*?)\}", parser, re.S)
ev_map = dict((int(k), v) for k, v in re.findall(r"(\d+):\s*\"(\w+)\"", map_block.group(1))) if map_block else {}
mismatch = []
for idx, name in enumerate(evs):
    short = name[3:]
    if ev_map.get(idx) != short:
        mismatch.append("{}:{} 应为 {}".format(idx, ev_map.get(idx), short))
check("事件枚举与 EV_NAMES 一一对应", not mismatch, "; ".join(mismatch))

# 5) topic / client id 三处一致
for macro in ["MQTT_CLIENT_ID", "TOPIC_TELEM", "TOPIC_ALARM", "TOPIC_CMD", "TOPIC_STATUS"]:
    mm = re.search(r'#define\s+%s\s+"([^"]+)"' % macro, cfg)
    val = mm.group(1) if mm else ""
    check("{} 已定义且写入 README".format(macro),
          bool(val) and (val in readme), val)

# 6) Flash 日志：容量与扇区匹配
cap = re.search(r"#define\s+APP_LOG_CAP\s+(\d+)", rd("Modules/Inc/app_log.h"))
addr = re.search(r"#define\s+LOG_FLASH_ADDR\s+(0x[0-9A-Fa-f]+)u", log_c)
sec = re.search(r"#define\s+LOG_FLASH_SECTOR\s+FLASH_SECTOR_(\d+)", log_c)
cap_n = int(cap.group(1)) if cap else 0
check("日志容量 128 条", cap_n == 128, str(cap_n))
check("日志扇区地址与扇区号一致",
      bool(addr and sec) and int(addr.group(1), 16) == 0x08000000 + {3: 0xC000}.get(int(sec.group(1)), -1),
      "{} / sector {}".format(addr.group(1) if addr else "?", sec.group(1) if sec else "?"))
check("日志不覆盖代码区", bool(addr) and int(addr.group(1), 16) >= 0x0800C000)
check("128×24B 不超 16KB 扇区", cap_n * 24 <= 16384)

# 7) 调试输出加锁（monitor/alarm 双任务并发）
check("DBG_Printf 有互斥保护", "xSemaphoreTake" in dbg and "xSemaphoreGive" in dbg)

# 8) 网络断线检测与重连
check("重连前有关闭旧 socket", "AT+CIPCLOSE" in rd("Modules/Src/bsp_net.c"))
check("QoS1 重发置 DUP", "0x08u" in net)
check("status 主题 retain", "retain = 1u" in net)

# 9) FreeRTOS 向量表对接：漏了映射，vTaskStartScheduler 的 svc 0 会跳到空函数后 HardFault
fcfg = rd("Core/Inc/FreeRTOSConfig.h")
it_c = strip_comments(rd("Core/Src/stm32f4xx_it.c"))
check("vPortSVCHandler 映射到 SVC_Handler",
      re.search(r"#define\s+vPortSVCHandler\s+SVC_Handler", fcfg) is not None)
check("xPortPendSVHandler 映射到 PendSV_Handler",
      re.search(r"#define\s+xPortPendSVHandler\s+PendSV_Handler", fcfg) is not None)
check("stm32f4xx_it.c 不定义空 SVC/PendSV",
      re.search(r"void\s+(SVC|PendSV)_Handler\s*\(\s*void\s*\)\s*\{", it_c) is None)
check("HardFault 现场落 RAM 可读", "g_fault" in it_c and "0xFA17CAFE" in it_c)

# 10) 报警保持与静音、J1 逐帧判据（答辩口径必须与实现一致）
alarm_c = strip_comments(rd("Modules/Src/app_alarm.c"))
mon_c = strip_comments(rd("Modules/Src/app_monitor.c"))
hmi_c = strip_comments(rd("Modules/Src/bsp_hmi.c"))
check("声光有自动复位（ALARM_HOLD_MS）",
      "ALARM_HOLD_MS" in cfg and "ALARM_HOLD_MS" in alarm_c and "s_alarm_since_ms" in alarm_c)
check("短按静音走 App_Alarm_RequestSilence", "App_Alarm_RequestSilence" in hmi_c
      and "App_Alarm_RequestSilence" in rd("Modules/Inc/app_alarm.h"))
check("静音不写 Flash 日志", "App_Log_Push" not in alarm_c)
check("J1 用逐帧 dmax 累积而非窗口峰值",
      re.search(r"if\s*\(dmax\s*>\s*th_peak\)", mon_c) is not None
      and "s_ctx.peak_g > th_peak" not in mon_c)

print("")
if fails:
    print("共 {} 项不一致：{}".format(len(fails), ", ".join(fails)))
    sys.exit(1)
print("全部一致性检查通过。")
