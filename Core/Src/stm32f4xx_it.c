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

/* ---------- 故障黑匣子：HardFault 现场存 RAM，可用 ST-Link 直接读出 ---------- */
typedef struct {
    uint32_t magic;     /* 0xFA17CAFE 表示已捕获 */
    uint32_t from_psp;  /* 1 = 出错时用 PSP（任务栈），0 = MSP */
    uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;
    uint32_t cfsr, hfsr, mmfar, bfar;
} fault_blk_t;

volatile fault_blk_t g_fault;

__attribute__((used)) void fault_dump(uint32_t *frame, uint32_t from_psp)
{
    g_fault.r0   = frame[0];
    g_fault.r1   = frame[1];
    g_fault.r2   = frame[2];
    g_fault.r3   = frame[3];
    g_fault.r12  = frame[4];
    g_fault.lr   = frame[5];
    g_fault.pc   = frame[6];
    g_fault.xpsr = frame[7];
    g_fault.cfsr = SCB->CFSR;
    g_fault.hfsr = SCB->HFSR;
    g_fault.mmfar = SCB->MMFAR;
    g_fault.bfar  = SCB->BFAR;
    g_fault.from_psp = from_psp;
    g_fault.magic = 0xFA17CAFEu;
    while (1) {
    }
}

__attribute__((naked)) void HardFault_Handler(void)
{
    __asm volatile(
        "tst   lr, #4        \n"
        "ite   eq            \n"
        "mrseq r0, msp       \n"
        "mrsne r0, psp       \n"
        "mov   r1, #0        \n"
        "it    ne            \n"
        "movne r1, #1        \n"
        "b     fault_dump    \n");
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

/* SVC_Handler / PendSV_Handler 由 FreeRTOS port.c 提供（FreeRTOSConfig.h 里做了
   vPortSVCHandler -> SVC_Handler、xPortPendSVHandler -> PendSV_Handler 的重命名），
   这里不能再定义空实现，否则会和 port.o 重复定义并把调度器打断。 */

void DebugMon_Handler(void)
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
