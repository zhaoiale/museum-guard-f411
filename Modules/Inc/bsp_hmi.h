/**
  ******************************************************************************
  * @file    bsp_hmi.h
  * @brief   人机交互：有源蜂鸣器(PB0)/双LED(PA4,PA5)/模式键(PA8)/OLED(SSD1306)
  ******************************************************************************
  */
#ifndef BSP_HMI_H
#define BSP_HMI_H

#include <stdint.h>
#include <stdbool.h>

int  BSP_HMI_Init(void);

void Alarm_Set(bool on);          /* 低电平触发：on -> PB0 输出低 */
void Led_Set(uint8_t idx, bool on);/* idx: 1=PA4, 2=PA5 */
bool Key_Pressed(void);           /* PA8 按下为低 */
void Key_Poll_LongPress(void);    /* 由 5ms 任务调用，累计长按 3s 触发模式切换 */

int  OLED_Init(void);
void OLED_Clear(void);
/* 行号 0..7，每行 8px，21 个 6x8 ASCII 字符 */
int  OLED_ShowLine(uint8_t line, const char *text);
int  OLED_Printf(uint8_t line, const char *fmt, ...);

#endif /* BSP_HMI_H */
