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
    buf[pos++] = 0x02;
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
                              uint8_t qos, uint16_t pid)
{
    uint16_t pos = 0, rl_pos, tlen, plen;
    uint8_t rlen;

    if (buf == NULL || topic == NULL || payload == NULL || buf_len < 16u) return 0;
    tlen = (uint16_t)strlen(topic);
    plen = (uint16_t)strlen(payload);
    if ((uint32_t)plen + (uint32_t)tlen + 8u > (uint32_t)buf_len) return 0;

    buf[pos++] = (uint8_t)(0x30u | (uint8_t)(qos << 1));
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
    for (i = 0; i + 3 < n; i++) {
        if ((uint8_t)rx[i] == 0x40u &&
            (uint8_t)rx[i + 2] == (uint8_t)(pid >> 8) &&
            (uint8_t)rx[i + 3] == (uint8_t)(pid & 0xFFu)) {
            return true;
        }
    }
    return false;
}

static int publish(const char *topic, const char *payload, uint8_t qos)
{
    uint8_t  pkt[AT_MAX_PAYLOAD];
    uint16_t n, pid = 0;
    uint8_t  retry = 0;

    if (!s_mqtt_up) return -1;

    if (qos > 0u) pid = next_pid();
    n = build_publish(pkt, (uint16_t)sizeof(pkt), topic, payload, qos, pid);
    if (n == 0u) return -1;

    do {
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
    uint16_t n, pid;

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

    (void)snprintf(json, sizeof(json),
                   "{\"t\":%d.%d,\"rh\":%d.%d,\"pk\":%d.%03d,\"dc\":%d.%03d,"
                   "\"n\":%u,\"mode\":\"%s\",\"alarm\":%u,\"log\":%lu}",
                   (int)temp_c, (int)((temp_c - (int)temp_c) * 10.0f + 0.5f),
                   (int)rh, (int)((rh - (int)rh) * 10.0f + 0.5f),
                   (int)peak_g, (int)((peak_g - (int)peak_g) * 1000.0f + 0.5f),
                   (int)daxis_g, (int)((daxis_g - (int)daxis_g) * 1000.0f + 0.5f),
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

static void sniff_incoming(void)
{
    char rx[192];
    int  n, i;
    static char carry[96];
    static uint16_t carry_len;

    n = BSP_Net_Read(rx, (uint16_t)sizeof(rx), IPD_SNIFF_MS);
    if (n <= 0) return;

    /* 拼接上次未处理完的尾巴，避免 +IPD 头被拆包丢掉 */
    if (carry_len > 0u) {
        uint16_t room = (uint16_t)(sizeof(carry) - carry_len);
        uint16_t cp = (n < (int)room) ? (uint16_t)n : room;
        memcpy(&carry[carry_len], rx, cp);
        carry_len = (uint16_t)(carry_len + cp);
        if (carry_len < 5u) return;
        rx[0] = '\0';
        n = 0;
        for (i = 0; i + 6 < (int)carry_len; i++) {
            if (memcmp(&carry[i], "+IPD,", 5) == 0) {
                uint16_t len = 0;
                int j = i + 5;
                while (j < (int)carry_len && carry[j] >= '0' && carry[j] <= '9') {
                    len = (uint16_t)(len * 10u + (uint16_t)(carry[j] - '0'));
                    j++;
                }
                if (j < (int)carry_len && carry[j] == ':' && len > 0u &&
                    (j + 1 + (int)len) <= (int)carry_len) {
                    handle_ipd(&carry[j + 1], len);
                    carry_len = 0;
                    return;
                }
            }
        }
        carry_len = 0;
        return;
    }

    for (i = 0; i + 6 < n; i++) {
        if (memcmp(&rx[i], "+IPD,", 5) == 0) {
            uint16_t len = 0;
            int j = i + 5;
            while (j < n && rx[j] >= '0' && rx[j] <= '9') {
                len = (uint16_t)(len * 10u + (uint16_t)(rx[j] - '0'));
                j++;
            }
            if (j < n && rx[j] == ':') {
                j++;
                if (j < n && len > 0u) {
                    if ((j + (int)len) <= n) {
                        handle_ipd(&rx[j], len);
                    } else {
                        uint16_t rem = (uint16_t)(n - j);
                        memcpy(carry, &rx[j], rem);
                        carry_len = rem;
                    }
                }
            }
            return;
        }
    }
}

/* ---------- 任务 ---------- */
static int drain_one(void)
{
    net_msg_t msg;
    const char *topic;
    uint8_t qos = 1u;

    if (xQueueReceive(s_out_q, &msg, 0) != pdTRUE) {
        return 0;
    }
    switch (msg.type) {
        case MSG_ALARM:  topic = TOPIC_ALARM;  break;
        case MSG_STATUS: topic = TOPIC_STATUS; break;
        case MSG_TELEM:  topic = TOPIC_TELEM;  qos = 0u; break;
        default: return 0;
    }
    (void)publish(topic, msg.payload, qos);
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
