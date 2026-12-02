/**
  ******************************************************************************
  * @file    app_log.h
  * @brief   报警 Flash 环形日志（掉电不丢）+ 模式掉电保持（RTC 备份寄存器）
  ******************************************************************************
  */
#ifndef APP_LOG_H
#define APP_LOG_H

#include <stdint.h>
#include <stdbool.h>
#include "app_alarm.h"

#define APP_LOG_CAP        128u
#define APP_LOG_NO_EVENT   0xFFFFu

typedef struct {
    uint32_t     idx;
    app_evt_id_t ev;
    uint8_t      level;
    float        value;
    uint32_t     ts_ms;     /* 上电后 tick，未接 RTC 时用它做先后排序 */
} app_log_rec_t;

int      App_Log_Init(void);
int      App_Log_Push(app_evt_id_t ev, float value, uint8_t level);
uint32_t App_Log_Count(void);
/* back_index: 0 = 最新一条，1 = 往前一条；成功返回 0 */
int      App_Log_Read(uint32_t back_index, app_log_rec_t *out);

/* 模式掉电保持：RTC 备份寄存器 BKP0R（VBAT/复位不丢） */
int       App_Mode_Save(sys_mode_t mode);
sys_mode_t App_Mode_Restore(void);
bool      App_Mode_IsStored(void);

#endif /* APP_LOG_H */
