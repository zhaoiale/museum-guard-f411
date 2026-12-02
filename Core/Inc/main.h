/**
  ******************************************************************************
  * @file    main.h
  * @brief   展柜文物微动感知与双模式安防监测系统 - 主头文件
  * @note    主控 STM32F411CEU6 / 96MHz / FreeRTOS(CMSIS-RTOS v2)
  ******************************************************************************
  */
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"
#include <stdint.h>
#include <stdbool.h>

/* ---------- 板级引脚（与设计方案一致） ---------- */
#define PIR_Pin            GPIO_PIN_0     /* HC-SR501 人体红外，5V 供电，输出3.3V */
#define PIR_GPIO_Port      GPIOA

#define REED_Pin           GPIO_PIN_1     /* 干簧管，内部上拉，磁铁靠近拉低 */
#define REED_GPIO_Port     GPIOA

#define MPU_INT_Pin        GPIO_PIN_5     /* MPU6050 INT，EXTI 双边沿 */
#define MPU_INT_GPIO_Port  GPIOB
#define MPU_INT_EXTI_IRQn  EXTI9_5_IRQn

#define BUZZER_Pin         GPIO_PIN_0     /* 有源蜂鸣器，低电平触发 */
#define BUZZER_GPIO_Port   GPIOB

#define LED1_Pin           GPIO_PIN_4
#define LED1_GPIO_Port     GPIOA
#define LED2_Pin           GPIO_PIN_5
#define LED2_GPIO_Port     GPIOA

#define MODE_KEY_Pin       GPIO_PIN_8     /* 模式切换键，内部上拉，按下为低 */
#define MODE_KEY_GPIO_Port GPIOA

void Error_Handler(void);

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
