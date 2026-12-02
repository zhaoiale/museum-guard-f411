/**
  ******************************************************************************
  * @file    app_net.c
  * @brief   MQTT 3.1.1 轻量客户端 + 非阻塞发送队列
  *          - CONNECT / SUBSCRIBE / PUBLISH(QoS0/1，PUBACK 等待 + 重发)
  *          - 报警/模式/遥测全部入队，由 net 任务统一发送（不阻塞报警任务）
  *          - 解析 +IPD 云端指令：open / closed / toggle / mute
  ******************************************************************************
  */
#include "board.h"
#include "app_config.h"
#include "app_net.h"
#include "app_monitor.h"
#include "app_log.h"
#include "bsp_net.h"
#include "bsp_sensors.h"
#include "bsp_hmi.h"
#include "bsp_debug.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include <string.h>
#include <stdio.h>

#define PUB_RETRY        1u
#define NET_QUEUE_LEN    8u
#define NET_TICK_MS      100u
#define IPD_SNIFF_MS     20u
#define RECONNECT_MS     5000u

typedef enum {
    MSG_ALARM = 0,
    MSG_STATUS,
    MSG_TELEM
} msg_type_t;

typedef struct {
    uint8_t type;
    char    payload[152];
} net_msg_t;

static QueueHandle_t s_out_q;
static bool     s_mqtt_up;
static uint16_t s_packet_id = 1;
static uint32_t s_drop_cnt;

static void ipd_feed(const char *data, uint16_t len);   /* 前置：PUBACK 等待时也要收指令 */

/* ---------- 报文拼装 ---------- */
static uint16_t rem_len_encode(uint8_t *buf, uint32_t len)
{
    uint16_t i = 0;
    do {
        uint8_t byte = (uint8_t)(len % 128u);
        len /= 128u;
        if (len > 0u) byte |= 0x80u;
        buf[i++] = byte;
    } while (len > 0u);
    return i;
}

static uint16_t next_pid(void)
{
    uint16_t pid = s_packet_id++;
    if (s_packet_id == 0u) s_packet_id = 1u;
    if (pid == 0u) pid = 1u;
    return pid;
}

static uint16_t build_connect(uint8_t *buf, uint16_t buf_len)
{
    uint16_t pos = 0, rl_pos;
    uint8_t idlen;
    uint8_t rlen;

    if (buf_len < 96u) return 0;
    buf[pos++] = 0x10;
    rl_pos = pos++;
    buf[pos++] = 0x00; buf[pos++] = 0x04;
    buf[pos++] = 'M'; buf[pos++] = 'Q'; buf[pos++] = 'T'; buf[pos++] = 'T';
    buf[pos++] = 0x04;
    buf[pos++] = 0x06;      /* bit2 Will Flag + bit1 Clean Session；遗嘱 QoS0 不保留 */
    buf[pos++] = 0x00; buf[pos++] = 60u;

    idlen = (uint8_t)strlen(MQTT_CLIENT_ID);
    buf[pos++] = 0x00; buf[pos++] = idlen;
    memcpy(&buf[pos], MQTT_CLIENT_ID, idlen);
    pos = (uint16_t)(pos + idlen);

    buf[pos++] = 0x00; buf[pos++] = (uint8_t)strlen(TOPIC_STATUS);
    memcpy(&buf[pos], TOPIC_STATUS, strlen(TOPIC_STATUS));
    pos = (uint16_t)(pos + strlen(TOPIC_STATUS));
    memcpy(&buf[pos], "offline", 7u);
    pos = (uint16_t)(pos + 7u);

    rlen = (uint8_t)rem_len_encode(&buf[rl_pos], (uint32_t)(pos - rl_pos - 1u));
    return (rlen == 1u) ? pos : 0;
}

static uint16_t build_subscribe(uint8_t *buf, uint16_t buf_len,
                                const char *topic, uint16_t pid)
{
    uint16_t pos = 0, rl_pos, tlen;
    uint8_t rlen;

    tlen = (uint16_t)strlen(topic);
    if (buf_len < (uint16_t)(tlen + 12u)) return 0;
    buf[pos++] = 0x82;
    rl_pos = pos++;
    buf[pos++] = (uint8_t)(pid >> 8);
    buf[pos++] = (uint8_t)(pid & 0xFFu);
    buf[pos++] = 0x00; buf[pos++] = (uint8_t)tlen;
    memcpy(&buf[pos], topic, tlen);
    pos = (uint16_t)(pos + tlen);
    buf[pos++] = 0x00;

    rlen = (uint8_t)rem_len_encode(&buf[rl_pos], (uint32_t)(pos - rl_pos - 1u));
    return (rlen == 1u) ? pos : 0;
}

static uint16_t build_publish(uint8_t *buf, uint16_t buf_len,
                              const char *topic, const char *payload,
                              uint8_t qos, uint16_t pid, uint8_t retain)
{
    uint16_t pos = 0, rl_pos, tlen, plen;
    uint8_t rlen;

    if (buf == NULL || topic == NULL || payload == NULL || buf_len < 16u) return 0;
    tlen = (uint16_t)strlen(topic);
    plen = (uint16_t)strlen(payload);
    if ((uint32_t)plen + (uint32_t)tlen + 8u > (uint32_t)buf_len) return 0;

    buf[pos++] = (uint8_t)(0x30u | (uint8_t)(qos << 1) | (retain ? 0x01u : 0x00u));
    rl_pos = pos++;
    buf[pos++] = 0x00; buf[pos++] = (uint8_t)tlen;
    memcpy(&buf[pos], topic, tlen);
    pos = (uint16_t)(pos + tlen);

    if (qos > 0u) {
        buf[pos++] = (uint8_t)(pid >> 8);
        buf[pos++] = (uint8_t)(pid & 0xFFu);
    }
    memcpy(&buf[pos], payload, plen);
    pos = (uint16_t)(pos + plen);

    rlen = (uint8_t)rem_len_encode(&buf[rl_pos], (uint32_t)(pos - rl_pos - 1u));
    return (rlen == 1u) ? pos : 0;
}

static bool wait_puback(uint16_t pid, uint32_t timeout_ms)
{
    char rx[96];
    int n, i;

    n = BSP_Net_Read(rx, (uint16_t)sizeof(rx), timeout_ms);
    if (n > 0) {
        ipd_feed(rx, (uint16_t)n);     /* 等 ACK 期间收到的 +IPD 指令不能丢 */
    }
    for (i = 0; i + 3 < n; i++) {
        /* PUBACK：0x40，Remaining Length 必须为 2，随后是 packet id */
        if ((uint8_t)rx[i] == 0x40u && (uint8_t)rx[i + 1] == 0x02u &&
            (uint8_t)rx[i + 2] == (uint8_t)(pid >> 8) &&
            (uint8_t)rx[i + 3] == (uint8_t)(pid & 0xFFu)) {
            return true;
        }
    }
    return false;
}

static int publish(const char *topic, const char *payload, uint8_t qos, uint8_t retain)
{
    uint8_t  pkt[AT_MAX_PAYLOAD];
    uint16_t n, pid = 0;
    uint8_t  retry = 0;

    if (!s_mqtt_up) return -1;

    if (qos > 0u) pid = next_pid();
    n = build_publish(pkt, (uint16_t)sizeof(pkt), topic, payload, qos, pid, retain);
    if (n == 0u) return -1;

    do {
        if (retry > 0u) {
            pkt[0] |= 0x08u;            /* 重发按协议置 DUP，broker 可识别重复报文 */
        }
        if (BSP_Net_SendData((const char *)pkt, n) != 0) {
            if (App_Net_Init() != 0) {
                s_mqtt_up = false;
                return -1;
            }
        }
        if (qos == 0u) return 0;
        if (wait_puback(pid, ACK_TIMEOUT_MS)) {
            return 0;
        }
        retry++;
    } while (retry <= PUB_RETRY);

    return -1;
}

/* ---------- 生命周期 ---------- */
int App_Net_Prepare(void)
{
    if (s_out_q == NULL) {
        s_out_q = xQueueCreate(NET_QUEUE_LEN, sizeof(net_msg_t));
    }
    return (s_out_q == NULL) ? -1 : 0;
}

int App_Net_Init(void)
{
    uint8_t  pkt[128];
    char     ack[8];
    uint16_t n, pid;
    int      got;

    if (App_Net_Prepare() != 0) {
        return -1;
    }

    s_mqtt_up = false;
    if (BSP_Net_Init() != 0) {
        return -1;
    }
    n = build_connect(pkt, (uint16_t)sizeof(pkt));
    if (n == 0u) return -1;
    if (BSP_Net_SendData((const char *)pkt, n) != 0) return -1;

    /* 必须等到 CONNACK(0x20 0x02 0x00 0x00)，否则不算上线 */
    got = BSP_Net_Read(ack, 4u, 2000u);
    if (got < 4 || (uint8_t)ack[0] != 0x20u || (uint8_t)ack[3] != 0x00u) {
        return -1;
    }
    s_mqtt_up = true;

    pid = next_pid();
    n = build_subscribe(pkt, (uint16_t)sizeof(pkt), TOPIC_CMD, pid);
    if (n > 0u) {
        (void)BSP_Net_SendData((const char *)pkt, n);
    }
    return 0;
}

bool App_Net_IsUp(void)
{
    return s_mqtt_up;
}

uint32_t App_Net_DropCount(void)
{
    return s_drop_cnt;
}

/* ---------- 入队（不阻塞调用者） ---------- */
static void enqueue(msg_type_t type, const char *payload)
{
    net_msg_t msg;

    if (s_out_q == NULL || payload == NULL) return;
    msg.type = (uint8_t)type;
    strncpy(msg.payload, payload, sizeof(msg.payload) - 1u);
    msg.payload[sizeof(msg.payload) - 1u] = '\0';

    if (xQueueSend(s_out_q, &msg, 0) != pdTRUE) {
        /* 队列满：丢最旧一条，保证最新报警能发出去 */
        net_msg_t drop;
        (void)xQueueReceive(s_out_q, &drop, 0);
        (void)xQueueSend(s_out_q, &msg, 0);
        s_drop_cnt++;
    }
}

void App_Net_PublishAlarm(const app_event_t *ev)
{
    char json[128];
    int v_milli, v_abs;

    if (ev == NULL) return;
    /* 不用 %f：MicroLib 浮点格式化不可靠，统一转整数 */
    v_milli = (int)((ev->value >= 0.0f) ? (ev->value * 1000.0f + 0.5f)
                                        : (ev->value * 1000.0f - 0.5f));
    v_abs = (v_milli < 0) ? -v_milli : v_milli;
    (void)snprintf(json, sizeof(json),
                   "{\"ev\":%d,\"v\":%s%d.%03d,\"lv\":%u,\"ts\":%lu}",
                   (int)ev->id, (v_milli < 0) ? "-" : "", v_abs / 1000, v_abs % 1000,
                   (unsigned)ev->level, (unsigned long)ev->ts_ms);
    enqueue(MSG_ALARM, json);
}

void App_Net_PublishMode(sys_mode_t mode)
{
    char json[64];
    const char *name = (mode == SYS_MODE_OPEN) ? "OPEN" : "CLOSED";
    (void)snprintf(json, sizeof(json), "{\"mode\":\"%s\"}", name);
    enqueue(MSG_STATUS, json);
}

void App_Net_PublishTelem(float temp_c, float rh, float peak_g,
                          float daxis_g, uint8_t events, sys_mode_t mode, bool alarm)
{
    char json[160];
    const char *name = (mode == SYS_MODE_OPEN) ? "OPEN" : "CLOSED";
    /* 先整体缩放到整数再拆整数/小数位：
       避免 48.96 被拼成 48.10（非法 JSON）、负温度被拼成 -5.-2 */
    int t10  = (int)(temp_c  * 10.0f   + ((temp_c  >= 0.0f) ? 0.5f : -0.5f));
    int rh10 = (int)(rh      * 10.0f   + ((rh      >= 0.0f) ? 0.5f : -0.5f));
    int pk   = (int)(peak_g  * 1000.0f + ((peak_g  >= 0.0f) ? 0.5f : -0.5f));
    int dc   = (int)(daxis_g * 1000.0f + ((daxis_g >= 0.0f) ? 0.5f : -0.5f));
    int t10a  = (t10  < 0) ? -t10  : t10;
    int rh10a = (rh10 < 0) ? -rh10 : rh10;
    int pka   = (pk   < 0) ? -pk   : pk;
    int dca   = (dc   < 0) ? -dc   : dc;

    (void)snprintf(json, sizeof(json),
                   "{\"t\":%s%d.%d,\"rh\":%s%d.%d,\"pk\":%s%d.%03d,\"dc\":%s%d.%03d,"
                   "\"n\":%u,\"mode\":\"%s\",\"alarm\":%u,\"log\":%lu}",
                   (t10 < 0) ? "-" : "", t10a / 10, t10a % 10,
                   (rh10 < 0) ? "-" : "", rh10a / 10, rh10a % 10,
                   (pk < 0) ? "-" : "", pka / 1000, pka % 1000,
                   (dc < 0) ? "-" : "", dca / 1000, dca % 1000,
                   (unsigned)events, name, alarm ? 1u : 0u,
                   (unsigned long)App_Log_Count());
    enqueue(MSG_TELEM, json);
}

/* ---------- +IPD 指令 ---------- */
static void handle_ipd(const char *body, uint16_t len)
{
    char buf[96];
    uint16_t n = (len < (uint16_t)(sizeof(buf) - 1u)) ? len : (uint16_t)(sizeof(buf) - 1u);
    memcpy(buf, body, n);
    buf[n] = '\0';

    if (strstr(buf, "\"open\"") != NULL) {
        if (App_Mode_Get() != SYS_MODE_OPEN) {
            App_Alarm_Post(EV_CMD, 1.0f, 0u);
            App_Mode_RequestToggle();
        }
    } else if (strstr(buf, "\"closed\"") != NULL) {
        if (App_Mode_Get() != SYS_MODE_CLOSED) {
            App_Alarm_Post(EV_CMD, 2.0f, 0u);
            App_Mode_RequestToggle();
        }
    } else if (strstr(buf, "\"toggle\"") != NULL) {
        App_Alarm_Post(EV_CMD, 3.0f, 0u);
        App_Mode_RequestToggle();
    } else if (strstr(buf, "\"mute\"") != NULL) {
        App_Alarm_Post(EV_CMD, 4.0f, 0u);
    }
}

/* ---------- +IPD 流式解析：累积缓冲，跨包/粘包/多条指令都能处理 ---------- */
#define IPD_BUF_LEN   256u

static char     s_ipd[IPD_BUF_LEN];
static uint16_t s_ipd_len;

static void ipd_feed(const char *data, uint16_t len)
{
    uint16_t room = (uint16_t)(IPD_BUF_LEN - s_ipd_len);
    uint16_t cp = (len < room) ? len : room;

    if (cp > 0u) {
        memcpy(&s_ipd[s_ipd_len], data, cp);
        s_ipd_len = (uint16_t)(s_ipd_len + cp);
    }

    for (;;) {
        int i, j = -1, found = -1;
        uint16_t plen = 0;
        uint16_t used;

        /* 找帧头 */
        for (i = 0; (i + 5) <= (int)s_ipd_len; i++) {
            if (memcmp(&s_ipd[i], "+IPD,", 5) == 0) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            /* 只留末尾 4 字节，防止 "+IPD" 被拆到两包之间 */
            if (s_ipd_len > 4u) {
                memmove(s_ipd, &s_ipd[s_ipd_len - 4u], 4u);
                s_ipd_len = 4u;
            }
            return;
        }
        if (found > 0) {
            memmove(s_ipd, &s_ipd[found], (size_t)(s_ipd_len - (uint16_t)found));
            s_ipd_len = (uint16_t)(s_ipd_len - (uint16_t)found);
        }

        /* 解析长度字段 */
        j = 5;
        while (j < (int)s_ipd_len && s_ipd[j] >= '0' && s_ipd[j] <= '9') {
            plen = (uint16_t)(plen * 10u + (uint16_t)(s_ipd[j] - '0'));
            j++;
        }
        if (j >= (int)s_ipd_len) {
            return;                     /* 长度位还没收完，等下一包 */
        }
        if (s_ipd[j] != ':') {
            /* 帧头损坏：丢掉这 5 个字节再扫 */
            memmove(s_ipd, &s_ipd[5], (size_t)(s_ipd_len - 5u));
            s_ipd_len = (uint16_t)(s_ipd_len - 5u);
            continue;
        }
        if (plen == 0u || plen > 200u) {
            /* 长度明显异常，丢弃整个头 */
            memmove(s_ipd, &s_ipd[j + 1], (size_t)(s_ipd_len - (uint16_t)(j + 1)));
            s_ipd_len = (uint16_t)(s_ipd_len - (uint16_t)(j + 1));
            continue;
        }
        if ((uint32_t)(j + 1) + plen > (uint32_t)s_ipd_len) {
            return;                     /* body 没收完，保留等下一包 */
        }

        handle_ipd(&s_ipd[j + 1], plen);
        used = (uint16_t)(j + 1) + plen;
        memmove(s_ipd, &s_ipd[used], (size_t)(s_ipd_len - used));
        s_ipd_len = (uint16_t)(s_ipd_len - used);
    }
}

static void sniff_incoming(void)
{
    char rx[128];
    char line[129];
    int  n = BSP_Net_Read(rx, (uint16_t)sizeof(rx), IPD_SNIFF_MS);

    if (n <= 0) return;

    /* broker 主动断开 / WiFi 掉线：立刻标记离线，不等下次发送失败才发现 */
    memcpy(line, rx, (size_t)n);
    line[n] = '\0';
    if (strstr(line, "CLOSED") != NULL || strstr(line, "DISCONNECT") != NULL) {
        s_mqtt_up = false;
        return;
    }
    ipd_feed(rx, (uint16_t)n);
}

/* ---------- 任务 ---------- */
static int drain_one(void)
{
    net_msg_t msg;
    const char *topic;
    uint8_t qos = 1u;
    uint8_t retain = 0u;

    if (xQueueReceive(s_out_q, &msg, 0) != pdTRUE) {
        return 0;
    }
    switch (msg.type) {
        case MSG_ALARM:  topic = TOPIC_ALARM;  break;
        case MSG_STATUS: topic = TOPIC_STATUS; retain = 1u; break;  /* 状态保留，后上线也能看到 */
        case MSG_TELEM:  topic = TOPIC_TELEM;  qos = 0u; break;
        default: return 0;
    }
    (void)publish(topic, msg.payload, qos, retain);
    return 1;
}

void App_Net_Task(void *argument)
{
    monitor_state_t st;
    uint32_t last_telem = 0;
    uint32_t last_reconnect = 0;
    uint16_t tick = 0;

    (void)argument;
    /* 网络初始化放在任务里：WiFi 连不上也不会挡住采样与显示 */
    (void)App_Net_Init();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(NET_TICK_MS));
        tick++;

        if (tick % (1000u / NET_TICK_MS) == 0u) {
            Led_Set(1, (tick / (1000u / NET_TICK_MS)) % 2u ? true : false);   /* 心跳 1Hz */
        }

        if (!s_mqtt_up) {
            if ((HAL_GetTick() - last_reconnect) >= RECONNECT_MS) {
                last_reconnect = HAL_GetTick();
                if (App_Net_Init() == 0) {
                    App_Net_PublishMode(App_Mode_Get());
                }
            }
            continue;
        }

        sniff_incoming();
        {
            uint8_t burst;
            for (burst = 0; burst < 2u; burst++) {
                if (drain_one() == 0) break;
            }
        }

        if ((HAL_GetTick() - last_telem) >= TELEM_PERIOD_MS) {
            last_telem = HAL_GetTick();
            App_Monitor_GetState(&st);
            App_Net_PublishTelem(st.temp_c, st.rh, st.peak_g, st.daxis_g,
                                 st.short_events, App_Mode_Get(), App_Alarm_IsActive());
        }
    }
}
