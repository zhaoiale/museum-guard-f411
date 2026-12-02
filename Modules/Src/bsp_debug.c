/**
  ******************************************************************************
  * @file    bsp_debug.c
  * @brief   USART1 调试输出 + CSV 记录（调试数据可直接贴到 PC 落盘分析）
  * @note    115200 8N1；1Hz 一行，单行 < 120 字节，不阻塞采样
  ******************************************************************************
  */
#include "board.h"
#include "bsp_debug.h"
#include "app_config.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#define DBG_UART   (&huart1)
#define DBG_LINE   160u

static SemaphoreHandle_t s_mtx;

int DBG_Init(void)
{
    if (s_mtx == NULL) {
        s_mtx = xSemaphoreCreateMutex();   /* monitor/alarm 两个任务都会打印，防止行交错 */
    }
    /* USART1 已在 main 初始化，这里只打表头 */
    DBG_Printf("# MuseumGuard CSV v1\r\n");
    DBG_Printf("# D: ts_ms,mode(0=closed,1=open),j1,j2,j3,ax,ay,az,peak,shift,"
               "t100,rh100,dtdt100,drhdt100,n10,log_cnt,net_up,alarm\r\n");
    DBG_Printf("# E: ts_ms,ev,value_milli,level\r\n");
    DBG_Printf("# ax/ay/az/peak/shift 单位 0.001g；t100 单位 0.01C；"
               "rh100 单位 0.01%%；dtdt100 单位 0.01C/min\r\n");
    return 0;
}

void DBG_Printf(const char *fmt, ...)
{
    char buf[DBG_LINE];
    va_list ap;
    size_t len;
    bool locked = false;

    if (fmt == NULL) return;
    va_start(ap, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    len = strlen(buf);
    if (len == 0u) return;

    /* 调度器未启动（main 初始化阶段）不能取信号量 */
    if (s_mtx != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(100)) == pdTRUE) {
            locked = true;
        }
    }
    (void)HAL_UART_Transmit(DBG_UART, (uint8_t *)buf, (uint16_t)len, 200);
    if (locked) {
        xSemaphoreGive(s_mtx);
    }
}

void DBG_Sample(uint32_t ts_ms, int mode, int j1, int j2, int j3,
                int ax, int ay, int az, int peak, int shift,
                int t100, int rh100, int dtdt100, int drhdt100,
                int n10, int log_cnt, int net_up, int alarm)
{
    DBG_Printf("D,%lu,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n",
               (unsigned long)ts_ms, mode, j1, j2, j3,
               ax, ay, az, peak, shift,
               t100, rh100, dtdt100, drhdt100,
               n10, log_cnt, net_up, alarm);
}

void DBG_Event(uint32_t ts_ms, int ev, int value_milli, int level)
{
    DBG_Printf("E,%lu,%d,%d,%d\r\n", (unsigned long)ts_ms, ev, value_milli, level);
}
