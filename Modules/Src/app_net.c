/**
  ******************************************************************************
  * @file    app_net.c
  * @brief   MQTT 3.1.1 轻量客户端：CONNECT / SUBSCRIBE / PUBLISH(QoS0/1)
  *          QoS1 带 PUBACK 等待与 3s 重发（幂等），并解析 +IPD 云端指令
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

#include "FreeRTOS.h"
#include "task.h"
#include <string.h>
#include <stdio.h>

#define PUB_RETRY        2u
#define IPD_SNIFF_MS     200u

static bool     s_mqtt_up;
static uint16_t s_packet_id = 1;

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
    buf[pos++] = 0x10;                    /* CONNECT */
    rl_pos = pos++;
    buf[pos++] = 0x00; buf[pos++] = 0x04;
    buf[pos++] = 'M'; buf[pos++] = 'Q'; buf[pos++] = 'T'; buf[pos++] = 'T';
    buf[pos++] = 0x04;                    /* level 4 */
    buf[pos++] = 0x02;                    /* clean session */
    buf[pos++] = 0x00; buf[pos++] = 60u;  /* keepalive 60s */

    idlen = (uint8_t)strlen(MQTT_CLIENT_ID);
    buf[pos++] = 0x00; buf[pos++] = idlen;
    memcpy(&buf[pos], MQTT_CLIENT_ID, idlen);
    pos = (uint16_t)(pos + idlen);

    /* 遗嘱：status = offline */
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
    buf[pos++] = 0x00;                     /* QoS0 订阅 */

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
    if ((uint32_t)plen + tlen + 8u > buf_len) return 0;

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

/* 等 PUBACK（0x40 REMAIN pid） */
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
            /* 链路断开：重连 WiFi+TCP 并重新 CONNECT/SUBSCRIBE */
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

/* ---------- 对外发布 ---------- */
int App_Net_Init(void)
{
    uint8_t  pkt[128];
    uint16_t n, pid;

    s_mqtt_up = false;
    if (BSP_Net_Init() != 0) {
        return -1;   /* 网络未就绪：系统仍按本地安防逻辑运行 */
    }
    n = build_connect(pkt, (uint16_t)sizeof(pkt));
    if (n == 0u) return -1;
    if (BSP_Net_SendData((const char *)pkt, n) != 0) return -1;
    s_mqtt_up = true;

    /* 订阅云端指令主题 */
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

void App_Net_PublishAlarm(const app_event_t *ev)
{
    char json[128];
    if (ev == NULL) return;
    (void)snprintf(json, sizeof(json),
                   "{\"ev\":%d,\"v\":%.3f,\"lv\":%u,\"ts\":%lu}",
                   (int)ev->id, ev->value, (unsigned)ev->level,
                   (unsigned long)ev->ts_ms);
    (void)publish(TOPIC_ALARM, json, 1u);
}

void App_Net_PublishMode(sys_mode_t mode)
{
    char json[64];
    const char *name = (mode == SYS_MODE_OPEN) ? "OPEN" : "CLOSED";
    (void)snprintf(json, sizeof(json), "{\"mode\":\"%s\"}", name);
    (void)publish(TOPIC_STATUS, json, 1u);
}

void App_Net_PublishTelem(float temp_c, float rh, float peak_g,
                          float daxis_g, uint8_t events, sys_mode_t mode, bool alarm)
{
    char json[160];
    const char *name = (mode == SYS_MODE_OPEN) ? "OPEN" : "CLOSED";

    (void)snprintf(json, sizeof(json),
                   "{\"t\":%.1f,\"rh\":%.1f,\"pk\":%.3f,\"dc\":%.3f,"
                   "\"n\":%u,\"mode\":\"%s\",\"alarm\":%u,\"log\":%lu}",
                   temp_c, rh, peak_g, daxis_g, (unsigned)events, name,
                   alarm ? 1u : 0u, (unsigned long)App_Log_Count());
    (void)publish(TOPIC_TELEM, json, 1u);
}

/* ---------- 云端指令（+IPD 解析） ---------- */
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

    n = BSP_Net_Read(rx, (uint16_t)sizeof(rx), IPD_SNIFF_MS);
    if (n <= 0) return;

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
                    handle_ipd(&rx[j], (uint16_t)((n - j < (int)len) ? (n - j) : (int)len));
                }
            }
            return;
        }
    }
}

/* ---------- 上报任务 ---------- */
void App_Net_Task(void *argument)
{
    monitor_state_t st;
    uint32_t last_telem = 0;
    bool led = false;

    (void)argument;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));

        led = !led;
        Led_Set(1, led);                     /* 每秒翻转：心跳灯 */

        if (s_mqtt_up) {
            sniff_incoming();                /* 消费缓存中的云端指令 */
        }

        if ((HAL_GetTick() - last_telem) >= TELEM_PERIOD_MS) {
            last_telem = HAL_GetTick();
            if (!s_mqtt_up) {
                if (App_Net_Init() == 0) {
                    App_Net_PublishMode(App_Mode_Get());
                }
            }
            App_Monitor_GetState(&st);
            if (s_mqtt_up) {
                App_Net_PublishTelem(st.temp_c, st.rh, st.peak_g, st.daxis_g,
                                     st.short_events, App_Mode_Get(), App_Alarm_IsActive());
            }
        }
    }
}
