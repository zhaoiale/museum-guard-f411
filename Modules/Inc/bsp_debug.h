/**
  ******************************************************************************
  * @file    bsp_debug.h
  * @brief   USART1 调试输出：供 PC 端脚本落盘成 CSV（调试数据留档）
  * @note    只支持整数格式串，禁止 %f（MicroLib 浮点格式化不稳）
  ******************************************************************************
  */
#ifndef BSP_DEBUG_H
#define BSP_DEBUG_H

#include <stdint.h>
#include <stdbool.h>

/* 启动时打印一次表头，PC 端据此识别 CSV 列 */
int  DBG_Init(void);
void DBG_Printf(const char *fmt, ...);

/* 1Hz 运行快照：数值全部按 1000/100 倍缩放成整数，避免浮点 printf */
void DBG_Sample(uint32_t ts_ms, int mode, int j1, int j2, int j3,
                int ax, int ay, int az, int peak, int shift,
                int t100, int rh100, int dtdt100, int drhdt100,
                int n10, int log_cnt, int net_up, int alarm);

/* 事件行：ev 枚举、value×1000、level */
void DBG_Event(uint32_t ts_ms, int ev, int value_milli, int level);

#endif /* BSP_DEBUG_H */
