/**
  ******************************************************************************
  * @file    app_monitor.c
  * @brief   200Hz 微动采样与三级判据（J1 峰值+持续 / J2 姿态偏移 / J3 短事件累积）
  ******************************************************************************
  */
#include "board.h"
#include "app_config.h"
#include "app_monitor.h"
#include "app_alarm.h"
#include "bsp_sensors.h"

#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

#define PEAK_WINDOW_MS     1000u
#define ENV_DIV            100u      /* 5ms × 100 = 500ms */
#define EVENT_RING_LEN     32u
#define ALARM_COOLDOWN_MS  2000u

static monitor_state_t s_state;
static float s_base[3];               /* 静态基线 (ax, ay, az) */
static uint32_t s_peak_ts;
static uint32_t s_over_ms;            /* 超过阈值的累计时长 */
static uint32_t s_last_alarm_ms;
static uint32_t s_event_ts[EVENT_RING_LEN];
static uint32_t s_event_idx;
static uint32_t s_env_div;
static float s_env_t_prev, s_env_rh_prev;
static uint32_t s_env_prev_ms;

int App_Monitor_Init(void)
{
    mpu_sample_t s;
    uint32_t i;
    float sum[3] = {0.0f, 0.0f, 0.0f};

    if (MPU6050_Init() != 0) {
        return -1;
    }
    /* 上电基线：取 200 个样本平均，作为 J2 的参考姿态 */
    for (i = 0; i < 200u; i++) {
        if (MPU6050_ReadAccel(&s) == 0) {
            sum[0] += s.ax; sum[1] += s.ay; sum[2] += s.az;
        }
        HAL_Delay(5);
    }
    s_base[0] = sum[0] / 200.0f;
    s_base[1] = sum[1] / 200.0f;
    s_base[2] = sum[2] / 200.0f;
    memset(&s_state, 0, sizeof(s_state));
    s_peak_ts = HAL_GetTick();
    return 0;
}

void App_Monitor_GetState(monitor_state_t *out)
{
    if (out != NULL) {
        *out = s_state;
    }
}

static float absf(float v)
{
    return (v < 0.0f) ? -v : v;
}

static uint32_t count_short_events(uint32_t now)
{
    uint32_t i, cnt = 0;
    for (i = 0; i < EVENT_RING_LEN; i++) {
        if (s_event_ts[i] != 0u && (now - s_event_ts[i]) <= WINDOW_10S_MS) {
            cnt++;
        }
    }
    return cnt;
}

static bool cooldown_ok(uint32_t now)
{
    if ((now - s_last_alarm_ms) < ALARM_COOLDOWN_MS) {
        return false;
    }
    s_last_alarm_ms = now;
    return true;
}

void App_Monitor_Task(void *argument)
{
    mpu_sample_t s;
    env_sample_t env;
    uint32_t now;
    float dx, dy, dz, dmax;
    uint32_t last_short_ms = 0;

    (void)argument;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_PERIOD_MS));
        now = HAL_GetTick();

        if (MPU6050_ReadAccel(&s) == 0) {
            dx = absf(s.ax - s_base[0]);
            dy = absf(s.ay - s_base[1]);
            dz = absf(s.az - s_base[2]);
            dmax = dx > dy ? dx : dy;
            dmax = dmax > dz ? dmax : dz;

            s_state.ax = s.ax;
            s_state.ay = s.ay;
            s_state.az = s.az;
            s_state.daxis_g = dmax;

            /* 1s 峰值窗口 */
            if ((now - s_peak_ts) >= PEAK_WINDOW_MS) {
                s_state.peak_g = dmax;
                s_peak_ts = now;
            } else if (dmax > s_state.peak_g) {
                s_state.peak_g = dmax;
            }

            /* J2：静态姿态偏移 */
            if (dmax > TH_DC_SHIFT_G) {
                if (!s_state.j2 && cooldown_ok(now)) {
                    s_state.j2 = true;
                    App_Alarm_Post(EV_VIB_J2, dmax, 1u);
                }
            } else {
                s_state.j2 = false;
            }

            /* J1：峰值超限且累计时长够 */
            if (s_state.peak_g > TH_PEAK_G) {
                s_over_ms += SAMPLE_PERIOD_MS;
            } else if (s_over_ms > 0u) {
                s_over_ms -= SAMPLE_PERIOD_MS;
            }
            if (s_over_ms >= TH_DURATION_MS && cooldown_ok(now)) {
                s_state.j1 = true;
                App_Alarm_Post(EV_VIB_J1, s_state.peak_g, 2u);
                s_event_ts[s_event_idx++ % EVENT_RING_LEN] = now;
                s_over_ms = 0;
            } else {
                s_state.j1 = false;
            }

            /* J3：10s 内短事件次数（300ms 去抖） */
            if (dmax > TH_DC_SHIFT_G * 0.5f) {
                if ((now - last_short_ms) > 300u) {
                    s_event_ts[s_event_idx++ % EVENT_RING_LEN] = now;
                    last_short_ms = now;
                }
            }
            s_state.short_events = (uint8_t)count_short_events(now);
            if (s_state.short_events >= TH_EVENT_COUNT) {
                s_state.j3 = true;
                if (cooldown_ok(now)) {
                    App_Alarm_Post(EV_VIB_J3, (float)s_state.short_events, 2u);
                }
            } else {
                s_state.j3 = false;
            }
        }

        /* 微环境：2Hz 采样，变化率判据（简化版，滑窗线性拟合待实现） */
        if (++s_env_div >= ENV_DIV) {
            uint32_t dt_ms;
            s_env_div = 0;
            if (SHT30_Read(&env) == 0) {
                dt_ms = now - s_env_prev_ms;
                if (dt_ms > 0u && s_env_prev_ms != 0u) {
                    float dt_min = (float)dt_ms / 60000.0f;
                    float dtdt = absf(env.temp_c - s_env_t_prev) / dt_min;
                    float drhdt = absf(env.rh - s_env_rh_prev) / dt_min;
                    if (dtdt > TH_DTDT_C_PER_MIN || drhdt > TH_DRHDT_PER_MIN) {
                        App_Alarm_Post(EV_ENV_ABNORMAL, dtdt, 1u);
                    }
                }
                s_env_t_prev = env.temp_c;
                s_env_rh_prev = env.rh;
                s_env_prev_ms = now;
            }
        }
    }
}
