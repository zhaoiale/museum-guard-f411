/**
  ******************************************************************************
  * @file    board.h
  * @brief   板级外设句柄与统一初始化入口
  ******************************************************************************
  */
#ifndef BOARD_H
#define BOARD_H

#include "main.h"

/* CubeHAL 句柄（在 main.c / hal_msp.c 中定义与初始化） */
extern I2C_HandleTypeDef  hi2c1;   /* PB6/PB7：MPU6050 + SHT30 + SSD1306 */
extern UART_HandleTypeDef huart1;  /* PA9/PA10：调试串口 115200 */
extern UART_HandleTypeDef huart2;  /* PA2/PA3：ESP-01S 115200 */
extern TIM_HandleTypeDef  htim10;  /* HAL 时基 1kHz（RTOS 独占 SysTick） */

/* 各 BSP 模块初始化，返回 0 表示成功 */
int  BSP_Sensors_Init(void);
int  BSP_HMI_Init(void);
int  BSP_Net_Init(void);
/* 传感器为必选（失败返回 -1）；OLED 缺失只降级不阻断 */
int  BSP_InitAll(void);

#endif /* BOARD_H */
