/**
  ******************************************************************************
  * @file    app_alarm.h
  * @brief   双模式状态机与报警事件定义
  ******************************************************************************
  */
#ifndef APP_ALARM_H
#define APP_ALARM_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    SYS_MODE_INIT = 0,
    SYS_MODE_OPEN,        /* 开馆：阈值 = k × 闭馆阈值 */
    SYS_MODE_CLOSED       /* 闭馆：最灵敏；故障安全默认此态 */
} sys_mode_t;

typedef enum {
    EV_NONE = 0,
    EV_VIB_J1,            /* 峰值 + 持续抖动 */
    EV_VIB_J2,            /* 静态姿态偏移 */
    EV_VIB_J3,            /* 10s 滑窗短事件累积 */
    EV_ENV_ABNORMAL,      /* 温湿度变化率超限 */
    EV_PIR,               /* 人体红外 */
    EV_REED_OPEN,         /* 干簧管断开 */
    EV_CMD,               /* 云端指令 */
    EV_MODE_TOGGLE        /* 长按切模式 */
} app_evt_id_t;

typedef struct {
    app_evt_id_t id;
    uint32_t     ts_ms;
    float        value;
    uint8_t      level;   /* 0=提示 1=一般 2=严重 */
} app_event_t;

int  App_Alarm_Init(void);
void App_Alarm_Task(void *argument);

void App_Alarm_Post(app_evt_id_t id, float value, uint8_t level);
void App_Mode_RequestToggle(void);
void App_Alarm_RequestSilence(void);   /* 就地静音：只关声光，不撤防、不写日志 */
sys_mode_t App_Mode_Get(void);
bool App_Alarm_IsActive(void);

#endif /* APP_ALARM_H */
