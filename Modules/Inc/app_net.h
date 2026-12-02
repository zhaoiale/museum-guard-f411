/**
  ******************************************************************************
  * @file    app_net.h
  * @brief   应用层通信：MQTT 报文拼装与上报任务
  ******************************************************************************
  */
#ifndef APP_NET_H
#define APP_NET_H

#include "app_alarm.h"

int  App_Net_Init(void);
void App_Net_Task(void *argument);

void App_Net_PublishAlarm(const app_event_t *ev);
void App_Net_PublishMode(sys_mode_t mode);
void App_Net_PublishTelem(float temp_c, float rh, bool alarm);

#endif /* APP_NET_H */
