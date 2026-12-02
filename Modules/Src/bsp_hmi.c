/**
  ******************************************************************************
  * @file    bsp_hmi.c
  * @brief   蜂鸣器/指示灯/按键/OLED 骨架实现
  ******************************************************************************
  */
#include "board.h"
#include "bsp_hmi.h"
#include "app_config.h"
#include "app_alarm.h"

#define OLED_ADDR   0x3Cu

static uint32_t s_key_ms = 0;

int BSP_HMI_Init(void)
{
    Alarm_Set(false);
    Led_Set(1, false);
    Led_Set(2, false);
    return OLED_Init();
}

void Alarm_Set(bool on)
{
    HAL_GPIO_WritePin(BUZZER_GPIO_Port, BUZZER_Pin, on ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

void Led_Set(uint8_t idx, bool on)
{
    if (idx == 1u) {
        HAL_GPIO_WritePin(LED1_GPIO_Port, LED1_Pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
    } else if (idx == 2u) {
        HAL_GPIO_WritePin(LED2_GPIO_Port, LED2_Pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

bool Key_Pressed(void)
{
    return (HAL_GPIO_ReadPin(MODE_KEY_GPIO_Port, MODE_KEY_Pin) == GPIO_PIN_RESET);
}

void Key_Poll_LongPress(void)
{
    if (Key_Pressed()) {
        s_key_ms += 5u;
        if (s_key_ms >= MODE_LONG_PRESS_MS) {
            s_key_ms = 0;
            App_Mode_RequestToggle();
        }
    } else {
        s_key_ms = 0;
    }
}

/* ---------- SSD1306 最小驱动 ---------- */
static int oled_cmd(uint8_t cmd)
{
    return (HAL_I2C_Master_Transmit(&hi2c1, OLED_ADDR << 1, &cmd, 1, 50) == HAL_OK) ? 0 : -1;
}

int OLED_Init(void)
{
    static const uint8_t seq[] = {
        0xAE, 0x20, 0x00, 0xB0, 0xC8, 0x00, 0x10, 0x40,
        0x81, 0x7F, 0xA1, 0xA6, 0xA8, 0x3F, 0xA4, 0xD3,
        0x00, 0xD5, 0x80, 0xD9, 0xF1, 0xDA, 0x12, 0xDB,
        0x40, 0x8D, 0x14, 0xAF
    };
    uint16_t i;
    for (i = 0; i < sizeof(seq); i++) {
        if (oled_cmd(seq[i]) != 0) {
            return -1;
        }
    }
    OLED_Clear();
    return 0;
}

void OLED_Clear(void)
{
    uint8_t page, col;
    for (page = 0; page < 8u; page++) {
        oled_cmd((uint8_t)(0xB0u + page));
        oled_cmd(0x00);
        oled_cmd(0x10);
        for (col = 0; col < 128u; col++) {
            oled_cmd(0x00);
        }
    }
}

int OLED_ShowLine(uint8_t line, const char *text)
{
    (void)line;
    (void)text;
    return -1;   /* 5x7 字模表待补充，先用串口打印调试信息 */
}
