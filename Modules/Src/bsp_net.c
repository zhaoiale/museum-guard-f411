/**
  ******************************************************************************
  * @file    bsp_net.c
  * @brief   ESP-01S AT 指令收发（UART2: PA2=TX, PA3=RX, 115200）
  * @note    注意：ESP 发射瞬时电流约 350mA，硬件必须独立 AMS1117 + 470uF
  ******************************************************************************
  */
#include "board.h"
#include "bsp_net.h"
#include "app_config.h"

#include <string.h>
#include <stdio.h>

#define RX_TOK_MAX  192u

static bool s_ready = false;

bool BSP_Net_IsReady(void)
{
    return s_ready;
}

void BSP_Net_Flush(void)
{
    uint8_t dummy;
    while (HAL_UART_Receive(&huart2, &dummy, 1, 1) == HAL_OK) {
        /* 丢弃残留 */
    }
}

/* 读字符流直到命中 expect / 错误关键字 / 超时；命中返 0 */
static int wait_token(const char *expect, uint32_t timeout_ms, char *cap, uint16_t cap_len)
{
    char rx[RX_TOK_MAX];
    uint16_t idx = 0;
    uint32_t start = HAL_GetTick();

    memset(rx, 0, sizeof(rx));
    while ((HAL_GetTick() - start) < timeout_ms) {
        uint8_t ch;
        if (HAL_UART_Receive(&huart2, &ch, 1, 10) == HAL_OK) {
            if (idx < (uint16_t)(sizeof(rx) - 1u)) {
                rx[idx++] = (char)ch;
            }
            if (expect != NULL && strstr(rx, expect) != NULL) {
                if (cap != NULL && cap_len > 0u) {
                    uint16_t n = (idx < cap_len) ? idx : (uint16_t)(cap_len - 1u);
                    memcpy(cap, rx, n);
                    cap[n] = '\0';
                }
                return 0;
            }
            if (strstr(rx, "ERROR") != NULL || strstr(rx, "FAIL") != NULL) {
                return -1;
            }
        }
    }
    if (cap != NULL && cap_len > 0u) {
        uint16_t n = (idx < cap_len) ? idx : (uint16_t)(cap_len - 1u);
        memcpy(cap, rx, n);
        cap[n] = '\0';
    }
    return (expect == NULL) ? 0 : -1;
}

int BSP_Net_AT(const char *cmd, const char *expect, uint32_t timeout_ms)
{
    if (cmd == NULL) return -1;

    if (cmd[0] != '\0') {
        BSP_Net_Flush();
        (void)HAL_UART_Transmit(&huart2, (uint8_t *)cmd, (uint16_t)strlen(cmd), 200);
        uint8_t crlf[2] = {'\r', '\n'};
        (void)HAL_UART_Transmit(&huart2, crlf, 2, 200);
    }
    return wait_token(expect, timeout_ms, NULL, 0);
}

/* 原始读取：读到超时或满缓冲，用于收 PUBACK / +IPD */
int BSP_Net_Read(char *out, uint16_t maxlen, uint32_t timeout_ms)
{
    uint32_t start = HAL_GetTick();
    uint16_t idx = 0;

    if (out == NULL || maxlen == 0u) return -1;

    while ((HAL_GetTick() - start) < timeout_ms) {
        uint8_t ch;
        if (HAL_UART_Receive(&huart2, &ch, 1, 20) == HAL_OK) {
            out[idx++] = (char)ch;
            start = HAL_GetTick();      /* 收到数据就续期 */
            if (idx >= maxlen) break;
        }
    }
    return (int)idx;
}

int BSP_Net_Init(void)
{
    s_ready = false;
    HAL_Delay(800);                                  /* ESP 上电启动时间 */
    if (BSP_Net_AT("AT", "OK", 1000) != 0) return -1;
    if (BSP_Net_AT("ATE0", "OK", 500) != 0) return -1;
    if (BSP_Net_AT("AT+CWMODE=1", "OK", 800) != 0) return -1;

    char cmd[96];
    (void)snprintf(cmd, sizeof(cmd), "AT+CWJAP=\"%s\",\"%s\"", WIFI_SSID, WIFI_PASS);
    if (BSP_Net_AT(cmd, "OK", 20000) != 0) return -1;

    if (BSP_Net_AT("AT+CIPMUX=0", "OK", 800) != 0) return -1;

    /* 重连前先关旧 socket：否则 ESP 回 "ALREADY CONNECTED"/ERROR，重连永远失败 */
    (void)BSP_Net_AT("AT+CIPCLOSE", NULL, 500);

    (void)snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%d", MQTT_HOST, MQTT_PORT);
    if (BSP_Net_AT(cmd, "OK", 10000) != 0) return -1;

    s_ready = true;
    return 0;
}

int BSP_Net_SendData(const char *payload, uint16_t len)
{
    char cmd[32];
    if (!s_ready || payload == NULL || len == 0u || len > AT_MAX_PAYLOAD) {
        return -1;
    }
    (void)snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%u", (unsigned)len);
    if (BSP_Net_AT(cmd, ">", 2000) != 0) return -1;

    (void)HAL_UART_Transmit(&huart2, (uint8_t *)payload, len, 2000);
    /* 只等 SEND OK，不再额外注入 \r\n，避免污染 socket 数据 */
    return wait_token("SEND OK", 5000, NULL, 0);
}
