/**
  ******************************************************************************
  * @file    app_alarm.c
  * @brief   双模式状态机 + 报警调度（INIT / OPEN / CLOSED）
  * @note    可靠性：转换互锁 500ms、故障安全默认 CLOSED、报警写 Flash 环形日志
  ******************************************************************************
  */
#include "board.h"
#include "app_config.h"
#include "app_alarm.h"
#include "app_net.h"
#include "app_log.h"
#include "bsp_hmi.h"
#include "bsp_debug.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#define EVT_QUEUE_LEN   16u

static QueueHandle_t s_evt_q;
static sys_mode_t s_mode = SYS_MODE_CLOSED;     /* 上电按故障安全先按闭馆处理 */
static volatile bool s_alarm = false;
static volatile bool s_toggle_req = false;
static volatile bool s_silence_req = false;
static uint32_t s_last_transition_ms = 0;
static uint32_t s_alarm_since_ms = 0;   /* 声光开始时刻，用于自动复位 */

int App_Alarm_Init(void)
{
    s_evt_q = xQueueCreate(EVT_QUEUE_LEN, sizeof(app_event_t));
    if (s_evt_q == NULL) {
        return -1;
    }
    (void)App_Log_Init();
    s_mode = App_Mode_Restore();      /* 掉电前模式，复位后沿用 */
    s_last_transition_ms = HAL_GetTick();
    return 0;
}

void App_Alarm_Post(app_evt_id_t id, float value, uint8_t level)
{
    app_event_t ev = { .id = id, .ts_ms = HAL_GetTick(), .value = value, .level = level };
    if (s_evt_q != NULL) {
        (void)xQueueSend(s_evt_q, &ev, 0);
    }
}

void App_Mode_RequestToggle(void)
{
    s_toggle_req = true;
}

void App_Alarm_RequestSilence(void)
{
    s_silence_req = true;
}

sys_mode_t App_Mode_Get(void)
{
    return s_mode;
}

bool App_Alarm_IsActive(void)
{
    return s_alarm;
}

static void enter_mode(sys_mode_t next)
{
    uint32_t now = HAL_GetTick();
    if ((now - s_last_transition_ms) < MODE_LOCKOUT_MS) {
        return;   /* 互锁：转换后 500ms 内不再响应 */
    }
    s_mode = next;
    s_last_transition_ms = now;
    App_Mode_Save(next);      /* 掉电保持：RTC 备份寄存器 */
}

static void raise_alarm(const app_event_t *ev)
{
    if (!s_alarm) {
        s_alarm_since_ms = HAL_GetTick();   /* 自动复位计时从“由静转动”开始 */
    }
    s_alarm = true;
    Alarm_Set(true);
    Led_Set(2, true);
    App_Net_PublishAlarm(ev);
    DBG_Event(ev->ts_ms, (int)ev->id, (int)(ev->value * 1000.0f), (int)ev->level);
}

static void clear_alarm(void)
{
    s_alarm = false;
    Alarm_Set(false);
    Led_Set(2, false);
}

/* 开馆态：只上报与留痕，不驱动声光，避免正常观众活动误报 */
static void log_only(const app_event_t *ev)
{
    App_Net_PublishAlarm(ev);
    DBG_Event(ev->ts_ms, (int)ev->id, (int)(ev->value * 1000.0f), 0);
}

void App_Alarm_Task(void *argument)
{
    app_event_t ev;

    (void)argument;
    for (;;) {
        if (xQueueReceive(s_evt_q, &ev, pdMS_TO_TICKS(200)) == pdTRUE) {
            if (ev.id == EV_MODE_TOGGLE) {
                enter_mode((s_mode == SYS_MODE_CLOSED) ? SYS_MODE_OPEN : SYS_MODE_CLOSED);
                clear_alarm();
                App_Net_PublishMode(s_mode);
            } else if (ev.id == EV_CMD) {
                /* 云端 mute（value=4）：就地解除声光，不再走报警流程 */
                if (ev.value >= 3.5f) {
                    clear_alarm();
                }
            } else if (ev.id == EV_REED_OPEN || ev.id == EV_PIR) {
                /* 开门/人体：闭馆态升级为二级，开馆态仅记录 */
                if (s_mode == SYS_MODE_CLOSED) {
                    ev.level = 2u;
                    raise_alarm(&ev);
                } else {
                    log_only(&ev);
                }
            } else {
                if (s_mode == SYS_MODE_CLOSED) {
                    raise_alarm(&ev);
                } else {
                    log_only(&ev);
                }
            }
        }

        if (s_toggle_req) {
            s_toggle_req = false;
            enter_mode((s_mode == SYS_MODE_CLOSED) ? SYS_MODE_OPEN : SYS_MODE_CLOSED);
            clear_alarm();
            App_Net_PublishMode(s_mode);
        }

        if (s_silence_req) {
            s_silence_req = false;
            /* 就地静音：只关声光；模式不变、不写日志、不发云端，
               监测任务继续跑，新事件可再次 raise_alarm() */
            clear_alarm();
        }

        /* 声光自动复位：没人理也不会一直响；新事件会重新置位计时 */
        if (s_alarm && (HAL_GetTick() - s_alarm_since_ms) >= ALARM_HOLD_MS) {
            clear_alarm();
        }
    }
}
