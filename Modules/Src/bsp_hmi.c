/**
  ******************************************************************************
  * @file    bsp_hmi.c
  * @brief   人机交互：有源蜂鸣器(PB0)/双LED(PA4,PA5)/模式键(PA8)/OLED(SSD1306 0x3C)
  ******************************************************************************
  */
#include "board.h"
#include "app_config.h"
#include "bsp_hmi.h"
#include "app_alarm.h"
#include "font6x8.h"

#include "FreeRTOS.h"
#include "task.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#define OLED_ADDR       (0x3C << 1)
#define OLED_W          128u
#define OLED_H          64u
#define OLED_PAGES      (OLED_H / 8u)
#define KEY_DEBOUNCE_MS 5u

static uint8_t s_fb[OLED_PAGES][OLED_W];
static uint32_t s_key_ms = 0;

/* ---------------- 蜂鸣器 / LED / 按键 ---------------- */
void Alarm_Set(bool on)
{
    /* 有源蜂鸣器低电平触发 */
    HAL_GPIO_WritePin(BUZZER_GPIO_Port, BUZZER_Pin, on ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

void Led_Set(uint8_t idx, bool on)
{
    GPIO_TypeDef *port = (idx == 1u) ? LED1_GPIO_Port : LED2_GPIO_Port;
    uint16_t pin = (idx == 1u) ? LED1_Pin : LED2_Pin;
    HAL_GPIO_WritePin(port, pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

bool Key_Pressed(void)
{
    return (HAL_GPIO_ReadPin(MODE_KEY_GPIO_Port, MODE_KEY_Pin) == GPIO_PIN_RESET);
}

void Key_Poll_LongPress(void)
{
    static bool fired = false;

    if (Key_Pressed()) {
        if (s_key_ms < MODE_LONG_PRESS_MS) {
            s_key_ms += KEY_DEBOUNCE_MS;
            if (s_key_ms >= MODE_LONG_PRESS_MS && !fired) {
                fired = true;
                App_Mode_RequestToggle();
            }
        }
    } else {
        /* 松手时：未满 3s 的短按 = 就地静音（只关声光，不撤防、不写日志）；
           满 3s 已在上面触发模式切换，这里不重复静音。 */
        if (!fired && s_key_ms >= 30u) {
            App_Alarm_RequestSilence();
        }
        s_key_ms = 0;
        fired = false;
    }
}

/* ---------------- SSD1306 ---------------- */
static int oled_cmd(uint8_t cmd)
{
    return (HAL_I2C_Mem_Write(&hi2c1, OLED_ADDR, 0x00,
                              I2C_MEMADD_SIZE_8BIT, &cmd, 1, 50) == HAL_OK) ? 0 : -1;
}

static int oled_cmd2(uint8_t c1, uint8_t c2)
{
    uint8_t buf[2] = { c1, c2 };
    return (HAL_I2C_Mem_Write(&hi2c1, OLED_ADDR, 0x00,
                              I2C_MEMADD_SIZE_8BIT, buf, 2, 50) == HAL_OK) ? 0 : -1;
}

static int oled_databuf(const uint8_t *data, uint16_t len)
{
    return (HAL_I2C_Mem_Write(&hi2c1, OLED_ADDR, 0x40,
                              I2C_MEMADD_SIZE_8BIT, (uint8_t *)data, len, 100) == HAL_OK) ? 0 : -1;
}

int OLED_Init(void)
{
    uint8_t seq[] = {
        0xAE,             /* display off */
        0xD5, 0x80,       /* clock div */
        0xA8, 0x3F,       /* multiplex 1/64 */
        0xD3, 0x00,       /* display offset */
        0x40,             /* start line 0 */
        0x8D, 0x14,       /* charge pump enable */
        0x20, 0x00,       /* horizontal addressing */
        0xA1,             /* segment remap */
        0xC8,             /* COM scan reversed */
        0xDA, 0x12,       /* COM pins */
        0x81, 0xCF,       /* contrast */
        0xD9, 0xF1,       /* pre-charge */
        0xDB, 0x40,       /* VCOMH */
        0xA4,             /* resume RAM content */
        0xA6,             /* normal (not inverted) */
        0x2E,             /* deactivate scroll */
        0xAF              /* display on */
    };
    uint16_t i;

    HAL_Delay(20);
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
    uint8_t page;
    int ret;
    memset(s_fb, 0, sizeof(s_fb));
    for (page = 0; page < OLED_PAGES; page++) {
        ret = oled_cmd((uint8_t)(0xB0 + page));
        ret |= oled_cmd2(0x00, 0x10);
        ret |= oled_databuf(s_fb[page], OLED_W);
        (void)ret;
    }
}

static int oled_refresh_page(uint8_t page)
{
    if (oled_cmd((uint8_t)(0xB0 + page)) != 0) return -1;
    if (oled_cmd2(0x00, 0x10) != 0) return -1;
    return oled_databuf(s_fb[page], OLED_W);
}

static void fb_putchar(uint8_t page, uint8_t col, uint8_t ch)
{
    const uint8_t *glyph;
    uint8_t i;

    if (ch < 0x20 || ch > 0x7E) {
        ch = '?';
    }
    glyph = font6x8[ch - 0x20];
    for (i = 0; i < 6u; i++) {
        if ((col + i) < OLED_W) {
            s_fb[page][col + i] = glyph[i];
        }
    }
}

int OLED_ShowLine(uint8_t line, const char *text)
{
    uint8_t page = (uint8_t)(line & 0x07u);
    uint8_t col = 0;

    if (text == NULL) {
        return -1;
    }
    memset(s_fb[page], 0, OLED_W);
    while (*text != '\0' && (col + 5u) < OLED_W) {
        fb_putchar(page, col, (uint8_t)*text);
        col = (uint8_t)(col + 6u);
        text++;
    }
    return oled_refresh_page(page);
}

int OLED_Printf(uint8_t line, const char *fmt, ...)
{
    char buf[24];
    va_list ap;

    va_start(ap, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return OLED_ShowLine(line, buf);
}

/* ---------------- 统一初始化 ---------------- */
int BSP_HMI_Init(void)
{
    Alarm_Set(false);
    Led_Set(1, false);
    Led_Set(2, false);
    return OLED_Init();
}
