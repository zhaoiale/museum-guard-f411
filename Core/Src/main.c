/**
  ******************************************************************************
  * @file    main.c
  * @brief   基于STM32的展柜文物微动感知与双模式安防监测系统
  *          主控：STM32F411CEU6 @ 96MHz（HSI+PLL）/ FreeRTOS（原生 API）
  ******************************************************************************
  * 引脚分配
  *   PA0  HC-SR501 输出（5V 供电，输出 3.3V 高电平）
  *   PA1  干簧管（内部上拉，磁铁靠近拉低）
  *   PA2/PA3  USART2 -> ESP-01S (115200)
  *   PA4/PA5  LED1/LED2
  *   PA8  模式键（内部上拉，按下为低）
  *   PA9/PA10 USART1 调试串口 (115200)
  *   PB0  有源蜂鸣器（低电平触发）
  *   PB5  MPU6050 INT -> EXTI
  *   PB6/PB7  I2C1：MPU6050(0x68) / SHT30(0x44) / SSD1306(0x3C)
  ******************************************************************************
  */
#include "main.h"
#include "board.h"
#include "app_config.h"
#include "bsp_sensors.h"
#include "bsp_hmi.h"
#include "bsp_net.h"
#include "app_monitor.h"
#include "app_alarm.h"
#include "app_net.h"
#include "bsp_debug.h"

#include "FreeRTOS.h"
#include "task.h"

/* ---------- 句柄 ---------- */
I2C_HandleTypeDef  hi2c1;
UART_HandleTypeDef huart1;
UART_HandleTypeDef huart2;
TIM_HandleTypeDef  htim10;

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_I2C1_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_USART2_UART_Init(void);

/* 启动失败定位：在停机前把失败点从调试串口打出来，便于现场排查 */
static void fatal(const char *tag)
{
    const char *p = tag;
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)"# FATAL:", 8u, 100);
    while (*p != '\0') {
        (void)HAL_UART_Transmit(&huart1, (uint8_t *)p, 1u, 20);
        p++;
    }
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)"\r\n", 2u, 20);
    Error_Handler();
}

int main(void)
{
    HAL_Init();
    SystemClock_Config();

    MX_GPIO_Init();
    MX_I2C1_Init();
    MX_USART1_UART_Init();
    MX_USART2_UART_Init();

    if (BSP_InitAll() != 0) {
        fatal("sensors");         /* MPU6050/SHT30 不在线：查 I2C 接线与上拉 */
    }

    (void)DBG_Init();             /* USART1：CSV 表头，供 PC 端落盘分析 */

    if (App_Alarm_Init() != 0) {
        fatal("alarm-init");
    }
    if (App_Monitor_Init() != 0) {
        fatal("monitor-init");
    }
    if (App_Net_Prepare() != 0) {
        fatal("net-queue");       /* 只建发送队列，不联网 */
    }

    if (xTaskCreate(App_Monitor_Task, "monitor", 640, NULL, 3, NULL) != pdPASS) fatal("task-monitor");
    if (xTaskCreate(App_Alarm_Task,   "alarm",   384, NULL, 4, NULL) != pdPASS) fatal("task-alarm");
    if (xTaskCreate(App_Net_Task,     "net",     768, NULL, 2, NULL) != pdPASS) fatal("task-net");

    vTaskStartScheduler();

    for (;;) {
        /* 调度器启动失败时才会走到这里 */
    }
}

/* ---------- HAL 时基：TIM10（SysTick 交给 FreeRTOS） ---------- */
HAL_StatusTypeDef HAL_InitTick(uint32_t TickPriority)
{
    RCC_ClkInitTypeDef clkconfig;
    uint32_t pFLatency;
    uint32_t timclk;

    __HAL_RCC_TIM10_CLK_ENABLE();
    HAL_RCC_GetClockConfig(&clkconfig, &pFLatency);

    timclk = HAL_RCC_GetPCLK2Freq();
    if (clkconfig.APB2CLKDivider != RCC_HCLK_DIV1) {
        timclk *= 2u;
    }

    htim10.Instance = TIM10;
    htim10.Init.Prescaler = (timclk / 1000000u) - 1u;
    htim10.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim10.Init.Period = 999u;
    htim10.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim10.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;

    if (HAL_TIM_Base_Init(&htim10) != HAL_OK) {
        return HAL_ERROR;
    }
    HAL_NVIC_SetPriority(TIM1_UP_TIM10_IRQn, TickPriority, 0u);
    HAL_NVIC_EnableIRQ(TIM1_UP_TIM10_IRQn);
    __HAL_TIM_CLEAR_FLAG(&htim10, TIM_FLAG_UPDATE);
    return HAL_TIM_Base_Start_IT(&htim10);
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM10) {
        HAL_IncTick();
    }
}

/* ---------- 时钟：HSI 16MHz -> PLL 96MHz ---------- */
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    osc.PLL.PLLM = 16;      /* 16MHz / 16 = 1MHz */
    osc.PLL.PLLN = 192;     /* 1MHz × 192 = 192MHz */
    osc.PLL.PLLP = RCC_PLLP_DIV2;  /* 96MHz */
    osc.PLL.PLLQ = 4;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        Error_Handler();
    }

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                    RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;   /* 48MHz */
    clk.APB2CLKDivider = RCC_HCLK_DIV1;   /* 96MHz */
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_3) != HAL_OK) {
        Error_Handler();
    }
}

/* ---------- GPIO ---------- */
static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();

    /* PA0 人体红外输入 */
    g.Pin = PIR_Pin;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(PIR_GPIO_Port, &g);

    /* PA1 干簧管输入（上拉） */
    g.Pin = REED_Pin;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(REED_GPIO_Port, &g);

    /* PA4/PA5 LED 输出 */
    g.Pin = LED1_Pin | LED2_Pin;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOA, &g);
    HAL_GPIO_WritePin(GPIOA, LED1_Pin | LED2_Pin, GPIO_PIN_RESET);

    /* PA8 模式键（上拉输入） */
    g.Pin = MODE_KEY_Pin;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(MODE_KEY_GPIO_Port, &g);

    /* PB0 蜂鸣器输出，默认不响（低电平触发 -> 默认高） */
    g.Pin = BUZZER_Pin;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(BUZZER_GPIO_Port, &g);
    HAL_GPIO_WritePin(BUZZER_GPIO_Port, BUZZER_Pin, GPIO_PIN_SET);

    /* PB5 MPU6050 INT，双边沿中断，优先级 5（允许调用 RTOS API） */
    g.Pin = MPU_INT_Pin;
    g.Mode = GPIO_MODE_IT_RISING_FALLING;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(MPU_INT_GPIO_Port, &g);
    HAL_NVIC_SetPriority(MPU_INT_EXTI_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(MPU_INT_EXTI_IRQn);
}

/* ---------- I2C1 ---------- */
static void MX_I2C1_Init(void)
{
    hi2c1.Instance = I2C1;
    hi2c1.Init.ClockSpeed = 400000;
    hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
    hi2c1.Init.OwnAddress1 = 0;
    hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c1.Init.OwnAddress2 = 0;
    hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(&hi2c1) != HAL_OK) {
        Error_Handler();
    }
}

/* ---------- USART1 调试 ---------- */
static void MX_USART1_UART_Init(void)
{
    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart1) != HAL_OK) {
        Error_Handler();
    }
}

/* ---------- USART2 ESP-01S ---------- */
static void MX_USART2_UART_Init(void)
{
    huart2.Instance = USART2;
    huart2.Init.BaudRate = 115200;
    huart2.Init.WordLength = UART_WORDLENGTH_8B;
    huart2.Init.StopBits = UART_STOPBITS_1;
    huart2.Init.Parity = UART_PARITY_NONE;
    huart2.Init.Mode = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }
}

/* ---------- BSP 统一初始化 ---------- */
int BSP_InitAll(void)
{
    if (BSP_Sensors_Init() != 0) {
        return -1;                      /* MPU6050/SHT30 不在线 -> 停机定位 */
    }
    (void)BSP_HMI_Init();               /* 声光与 OLED：失败只降级 */
    return 0;
}

void Error_Handler(void)
{
    __disable_irq();
    /* 故障指示：蜂鸣器长鸣 + 双灯常亮，便于现场定位 */
    HAL_GPIO_WritePin(BUZZER_GPIO_Port, BUZZER_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOA, LED1_Pin | LED2_Pin, GPIO_PIN_SET);
    for (;;) {
    }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;
}
#endif

/* ---------- FreeRTOS 钩子 ---------- */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    (void)pcTaskName;
    Error_Handler();
}

void vApplicationMallocFailedHook(void)
{
    Error_Handler();
}

