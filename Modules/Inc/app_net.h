/**
  ******************************************************************************
  * @file    app_net.h
  * @brief   应用层通信：MQTT 报文拼装、QoS1 确认重发、云端指令解析
  ******************************************************************************
  */
#ifndef APP_NET_H
#define APP_NET_H

#include "app_alarm.h"

int  App_Net_Prepare(void);   /* 只建发送队列，不联网；由 main 在启动调度器前调用 */
int  App_Net_Init(void);
void App_Net_Task(void *argument);

void App_Net_PublishAlarm(const app_event_t *ev);
void App_Net_PublishMode(sys_mode_t mode);
/* 遥测：温度/湿度/加速度峰值/相对基线偏移/短事件数/模式 */
void App_Net_PublishTelem(float temp_c, float rh, float peak_g,
                          float daxis_g, uint8_t events, sys_mode_t mode, bool alarm);
bool App_Net_IsUp(void);
uint32_t App_Net_DropCount(void);

#endif /* APP_NET_H */
