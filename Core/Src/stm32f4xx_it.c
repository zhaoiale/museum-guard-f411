/**
  ******************************************************************************
  * @file    stm32f4xx_it.c
  * @brief   中断服务程序：FreeRTOS 接管 SysTick，HAL 时基走 TIM10
  ******************************************************************************
  */
#include "main.h"
#include "board.h"
#include "stm32f4xx_it.h"
#include "FreeRTOS.h"
#include "task.h"

void NMI_Handler(void)
{
    while (1) {
    }
}

void HardFault_Handler(void)
{
    while (1) {
    }
}

void MemManage_Handler(void)
{
    while (1) {
    }
}

void BusFault_Handler(void)
{
    while (1) {
    }
}

void UsageFault_Handler(void)
{
    while (1) {
    }
}

void SVC_Handler(void)
{
}

void DebugMon_Handler(void)
{
}

void PendSV_Handler(void)
{
}

void SysTick_Handler(void)
{
    /* FreeRTOS 的 Cortex-M4F 端口在本工程中由 SysTick 提供节拍 */
    extern void xPortSysTickHandler(void);
    xPortSysTickHandler();
}

void EXTI9_5_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(MPU_INT_Pin);
}

void TIM1_UP_TIM10_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&htim10);  /* 1kHz -> HAL_IncTick() */
}
