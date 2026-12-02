/**
  ******************************************************************************
  * @file    bsp_net.h
  * @brief   ESP-01S（ESP8266）AT 传输层：只做“透传网卡”，协议在 app 层拼
  ******************************************************************************
  */
#ifndef BSP_NET_H
#define BSP_NET_H

#include <stdint.h>
#include <stdbool.h>

int  BSP_Net_Init(void);
/* 发送 AT 指令（自动补 \r\n），等待 expect 关键字出现；0 命中，-1 超时/错误 */
int  BSP_Net_AT(const char *cmd, const char *expect, uint32_t timeout_ms);
/* 单包发送（AT+CIPSEND 流程），len 不超过 AT_MAX_PAYLOAD */
int  BSP_Net_SendData(const char *payload, uint16_t len);
/* 原始接收（PUBACK / +IPD），返回读到的字节数 */
int  BSP_Net_Read(char *out, uint16_t maxlen, uint32_t timeout_ms);
void BSP_Net_Flush(void);
bool BSP_Net_IsReady(void);

#endif /* BSP_NET_H */
