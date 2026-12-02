/**
  ******************************************************************************
  * @file    app_net.c
  * @brief   MQTT 报文拼装 + 遥测/报警上报任务骨架
  * @note    单条 AT 载荷 ≤ 256 字节；QoS1 的 PUBACK 重发机制待实现
  ******************************************************************************
  */
#include "board.h"
#include "app_config.h"
#include "app_net.h"
#include "app_monitor.h"
#include "bsp_net.h"
#include "bsp_sensors.h"
#include "bsp_hmi.h"

#include "FreeRTOS.h"
#include "task.h"
#include <string.h>
#include <stdio.h>

static bool s_mqtt_up;
static uint16_t s_packet_id = 1;

/* ---------- MQTT 最小实现 ---------- */
static uint16_t mqtt_remaining_len_encode(uint8_t *buf, uint32_t len)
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

static uint16_t build_connect(uint8_t *buf, uint16_t buf_len)
{
    uint16_t pos = 0, rl_pos;
    uint32_t remaining;
    uint8_t idlen;
    uint8_t rlen;

    if (buf_len < 64u) return 0;
    buf[pos++] = 0x10;                    /* CONNECT */
    rl_pos = pos;
    pos++;                                /* 预留 1 字节（载荷 < 128） */

    buf[pos++] = 0x00; buf[pos++] = 0x04; /* 协议名 "MQTT" */
    buf[pos++] = 'M';  buf[pos++] = 'Q'; buf[pos++] = 'T'; buf[pos++] = 'T';
    buf[pos++] = 0x04;                    /* level 4 */
    buf[pos++] = 0x02;                    /* clean session */
    buf[pos++] = 0x00; buf[pos++] = 60u;  /* keepalive 60s */

    idlen = (uint8_t)strlen(MQTT_CLIENT_ID);
    buf[pos++] = 0x00; buf[pos++] = idlen;
    memcpy(&buf[pos], MQTT_CLIENT_ID, idlen);
    pos = (uint16_t)(pos + idlen);

    /* 遗嘱：status = offline */
    buf[pos++] = 0x00; buf[pos++] = 0x08;
    memcpy(&buf[pos], TOPIC_STATUS, strlen(TOPIC_STATUS));
    pos = (uint16_t)(pos + strlen(TOPIC_STATUS));
    buf[pos++] = 'o'; buf[pos++] = 'f'; buf[pos++] = 'f'; buf[pos++] = 'l';
    buf[pos++] = 'i'; buf[pos++] = 'n'; buf[pos++] = 'e';

    remaining = (uint32_t)(pos - rl_pos - 1u);
    rlen = (uint8_t)mqtt_remaining_len_encode(&buf[rl_pos], remaining);
    return (rlen == 1u) ? pos : 0;
}

static uint16_t build_publish(uint8_t *buf, uint16_t buf_len,
                              const char *topic, const char *payload,
                              uint8_t qos)
{
    uint16_t pos = 0, rl_pos;
    uint32_t remaining;
    uint16_t tlen, plen;
    uint8_t rlen;

    if (buf == NULL || topic == NULL || payload == NULL || buf_len < 16u) return 0;
    tlen = (uint16_t)strlen(topic);
    plen = (uint16_t)strlen(payload);

    buf[pos++] = (uint8_t)(0x30u | (uint8_t)(qos << 1));   /* PUBLISH */
    rl_pos = pos;
    pos++;

    buf[pos++] = 0x00; buf[pos++] = (uint8_t)tlen;
    memcpy(&buf[pos], topic, tlen);
    pos = (uint16_t)(pos + tlen);

    if (qos > 0u) {
        buf[pos++] = (uint8_t)(s_packet_id >> 8);
        buf[pos++] = (uint8_t)(s_packet_id & 0xFFu);
        s_packet_id++;
        if (s_packet_id == 0u) s_packet_id = 1u;
    }
    memcpy(&buf[pos], payload, plen);
    pos = (uint16_t)(pos + plen);

    remaining = (uint32_t)(pos - rl_pos - 1u);
    rlen = (uint8_t)mqtt_remaining_len_encode(&buf[rl_pos], remaining);

    return (rlen == 1u) ? pos : 0;
}

static void publish(const char *topic, const char *payload, uint8_t qos)
{
    uint8_t pkt[AT_MAX_PAYLOAD];
    uint16_t n;
    if (!s_mqtt_up) return;
    n = build_publish(pkt, (uint16_t)sizeof(pkt), topic, payload, qos);
    if (n > 0u) {
        (void)BSP_Net_SendData((const char *)pkt, n);
    }
}

int App_Net_Init(void)
{
    uint8_t pkt[128];
    uint16_t n;

    s_mqtt_up = false;
    if (BSP_Net_Init() != 0) {
        return -1;   /* 网络未就绪：系统仍按本地安防逻辑运行 */
    }
    n = build_connect(pkt, (uint16_t)sizeof(pkt));
    if (n > 0u) {
        (void)BSP_Net_SendData((const char *)pkt, n);
        s_mqtt_up = true;
    }
    return s_mqtt_up ? 0 : -1;
}

void App_Net_PublishAlarm(const app_event_t *ev)
{
    char json[128];
    if (ev == NULL) return;
    (void)snprintf(json, sizeof(json),
                   "{\"ev\":%d,\"v\":%.3f,\"lv\":%u,\"ts\":%lu}",
                   (int)ev->id, ev->value, (unsigned)ev->level,
                   (unsigned long)ev->ts_ms);
    publish(TOPIC_ALARM, json, 1u);
}

void App_Net_PublishMode(sys_mode_t mode)
{
    char json[64];
    const char *name = (mode == SYS_MODE_OPEN) ? "OPEN" : "CLOSED";
    (void)snprintf(json, sizeof(json), "{\"mode\":\"%s\"}", name);
    publish(TOPIC_STATUS, json, 1u);
}

void App_Net_PublishTelem(float temp_c, float rh, bool alarm)
{
    char json[96];
    (void)snprintf(json, sizeof(json),
                   "{\"t\":%.1f,\"rh\":%.1f,\"alarm\":%u}",
                   temp_c, rh, alarm ? 1u : 0u);
    publish(TOPIC_TELEM, json, 1u);
}

void App_Net_Task(void *argument)
{
    env_sample_t env;
    uint32_t last_telem = 0;
    bool led = false;

    (void)argument;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));

        led = !led;
        Led_Set(1, led);   /* 每秒翻转：心跳灯 */

        if ((HAL_GetTick() - last_telem) >= TELEM_PERIOD_MS) {
            last_telem = HAL_GetTick();
            if (SHT30_Read(&env) == 0) {
                App_Net_PublishTelem(env.temp_c, env.rh, App_Alarm_IsActive());
            }
        }
    }
}
