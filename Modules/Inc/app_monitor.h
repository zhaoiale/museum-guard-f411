/**
  ******************************************************************************
  * @file    app_monitor.h
  * @brief   微动感知任务：200Hz 采样 + J1/J2/J3 判据
  ******************************************************************************
  */
#ifndef APP_MONITOR_H
#define APP_MONITOR_H

#include <stdint.h>
#include <stdbool.h>

int  App_Monitor_Init(void);
void App_Monitor_Task(void *argument);

/* 供显示/上报读取的实时状态 */
typedef struct {
    float    ax, ay, az;
    float    peak_g;       /* 近 1s 峰值 */
    float    daxis_g;      /* 相对静态基线的最大偏移 */
    float    temp_c;       /* 柜内温度 */
    float    rh;           /* 柜内相对湿度 */
    float    dtdt;         /* 2min 滑窗拟合 dT/dt（℃/min） */
    float    drhdt;        /* 2min 滑窗拟合 dRH/dt（%/min） */
    uint8_t  short_events; /* 10s 滑窗内短事件数 */
    bool     j1, j2, j3;
} monitor_state_t;

void App_Monitor_GetState(monitor_state_t *out);

#endif /* APP_MONITOR_H */
