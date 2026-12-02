/**
  ******************************************************************************
  * @file    app_monitor.c
  * @brief   微动/微环境监测任务
  *          - MPU6050：FIFO 批量读取（DATA_RDY 触发），三级判据 J1/J2/J3
  *          - SHT30：2Hz 采样 + 2min 滑窗最小二乘拟合，判 |dT/dt|、|dRH/dt|
  *          - PIR / 干簧管：20ms 轮询 + 去抖，闭馆态升级报警
  *          - OLED：200ms 刷新运行状态
  ******************************************************************************
  */
#include "board.h"
#include "app_config.h"
#include "app_monitor.h"
#include "app_alarm.h"
#include "bsp_sensors.h"
#include "bsp_hmi.h"
#include "app_log.h"

#include "FreeRTOS.h"
#include "task.h"
#include <string.h>
#include <stdio.h>

#define PEAK_WINDOW_MS      1000u
#define ENV_DIV             100u       /* 5ms × 100 = 500ms */
#define ENV_RING_LEN        240u       /* 500ms × 240 = 120s */
#define ENV_MIN_FIT         30u        /* 至少 15s 数据才拟合 */
#define EVENT_RING_LEN      32u
#define ALARM_COOLDOWN_MS   2000u
#define PIR_COOLDOWN_MS     10000u
#define UI_DIV              100u       /* 5ms × 100 = 500ms，避免 I2C 刷屏拖慢采样 */
#define FIFO_MAX_SAMPLES    32u

typedef struct {
    float ax, ay, az;
    float peak_g;
    float dc_shift_g;
    float th_peak;
    float th_dc;
    float ema[3];
    float base[3];
    uint32_t over_ms;
    uint32_t peak_ts;
    uint32_t short_ts[EVENT_RING_LEN];
    uint32_t short_idx;
    uint32_t last_short_ms;
    uint32_t last_alarm_ms;
    uint32_t last_pir_ms;
    uint32_t pir_stable_ms;
    uint32_t reed_stable_ms;
    bool pir_prev;
    bool reed_prev;
    bool j1, j2, j3;
    uint8_t events_10s;
    float temp_c, rh;
    float dtdt, drhdt;
} mon_ctx_t;

static mon_ctx_t             s_ctx;
static monitor_state_t       s_state;
static env_sample_t          s_env_hist[ENV_RING_LEN];
static uint32_t              s_env_ts[ENV_RING_LEN];
static uint32_t              s_env_idx;
static uint32_t              s_env_cnt;
static uint32_t              s_env_div;
static uint32_t              s_ui_div;

static float absf(float v)
{
    return (v < 0.0f) ? -v : v;
}

/* ---------- 初始化 ---------- */
int App_Monitor_Init(void)
{
    mpu_sample_t s;
    uint32_t i;
    float sum[3] = {0.0f, 0.0f, 0.0f};

    /* MPU6050 已在 BSP_Sensors_Init 中完成复位/量程/FIFO 配置，这里只校验链路 */
    if (MPU6050_CheckId() != 0) {
        return -1;
    }
    /* 上电基线：取 200 个样本平均作为参考姿态 */
    for (i = 0; i < 200u; i++) {
        if (MPU6050_ReadAccel(&s) == 0) {
            sum[0] += s.ax; sum[1] += s.ay; sum[2] += s.az;
        }
        HAL_Delay(5);
    }
    s_ctx.base[0] = sum[0] / 200.0f;
    s_ctx.base[1] = sum[1] / 200.0f;
    s_ctx.base[2] = sum[2] / 200.0f;
    s_ctx.ema[0] = s_ctx.base[0];
    s_ctx.ema[1] = s_ctx.base[1];
    s_ctx.ema[2] = s_ctx.base[2];
    s_ctx.peak_ts = HAL_GetTick();
    s_ctx.pir_prev = (HAL_GPIO_ReadPin(PIR_GPIO_Port, PIR_Pin) == GPIO_PIN_SET);
    s_ctx.reed_prev = (HAL_GPIO_ReadPin(REED_GPIO_Port, REED_Pin) == GPIO_PIN_RESET);
    memset(&s_state, 0, sizeof(s_state));
    return 0;
}

void App_Monitor_GetState(monitor_state_t *out)
{
    if (out != NULL) {
        *out = s_state;
    }
}

/* ---------- 单样本判据 ---------- */
static float ring_count_events(uint32_t now)
{
    uint32_t i, cnt = 0;
    for (i = 0; i < EVENT_RING_LEN; i++) {
        if (s_ctx.short_ts[i] != 0u && (now - s_ctx.short_ts[i]) <= WINDOW_10S_MS) {
            cnt++;
        }
    }
    return (float)cnt;
}

static bool cooldown_ok(uint32_t now)
{
    if ((now - s_ctx.last_alarm_ms) < ALARM_COOLDOWN_MS) {
        return false;
    }
    s_ctx.last_alarm_ms = now;
    return true;
}

static void push_event(uint32_t now)
{
    s_ctx.short_ts[s_ctx.short_idx++ % EVENT_RING_LEN] = now;
}

static void process_sample(const mpu_sample_t *s, uint32_t now)
{
    float dx, dy, dz, dmax, shift;
    float th_peak, th_dc;
    uint8_t i;

    /* 开馆态按 k 倍放宽阈值（闭馆最灵敏） */
    if (App_Mode_Get() == SYS_MODE_OPEN) {
        th_peak = TH_PEAK_G * OPEN_THRESHOLD_K;
        th_dc = TH_DC_SHIFT_G * OPEN_THRESHOLD_K;
    } else {
        th_peak = TH_PEAK_G;
        th_dc = TH_DC_SHIFT_G;
    }
    s_ctx.th_peak = th_peak;
    s_ctx.th_dc = th_dc;
    s_ctx.ax = s->ax;
    s_ctx.ay = s->ay;
    s_ctx.az = s->az;

    /* 低通：约 250ms 时间常数，用于识别“静态姿态缓慢偏移” */
    for (i = 0; i < 3u; i++) {
        float v = (i == 0u) ? s->ax : ((i == 1u) ? s->ay : s->az);
        s_ctx.ema[i] += 0.02f * (v - s_ctx.ema[i]);
    }

    dx = absf(s->ax - s_ctx.base[0]);
    dy = absf(s->ay - s_ctx.base[1]);
    dz = absf(s->az - s_ctx.base[2]);
    dmax = (dx > dy) ? dx : dy;
    dmax = (dmax > dz) ? dmax : dz;

    /* 1s 峰值窗口 */
    if ((now - s_ctx.peak_ts) >= PEAK_WINDOW_MS) {
        s_ctx.peak_g = dmax;
        s_ctx.peak_ts = now;
    } else if (dmax > s_ctx.peak_g) {
        s_ctx.peak_g = dmax;
    }

    /* J1：峰值超限 + 累计时长 */
    if (s_ctx.peak_g > th_peak) {
        s_ctx.over_ms += SAMPLE_PERIOD_MS;
    } else if (s_ctx.over_ms > 0u) {
        s_ctx.over_ms -= SAMPLE_PERIOD_MS;
    }
    if (s_ctx.over_ms >= TH_DURATION_MS) {
        s_ctx.j1 = true;
        if (cooldown_ok(now)) {
            App_Alarm_Post(EV_VIB_J1, s_ctx.peak_g, 2u);
            App_Log_Push(EV_VIB_J1, s_ctx.peak_g, 2u);
            push_event(now);
        }
        s_ctx.over_ms = 0u;
    } else {
        s_ctx.j1 = false;
    }

    /* J2：滤波后姿态相对基线的偏移（缓慢倾斜/柜体变形） */
    shift = absf(s_ctx.ema[0] - s_ctx.base[0]);
    shift = (shift > absf(s_ctx.ema[1] - s_ctx.base[1])) ? shift : absf(s_ctx.ema[1] - s_ctx.base[1]);
    shift = (shift > absf(s_ctx.ema[2] - s_ctx.base[2])) ? shift : absf(s_ctx.ema[2] - s_ctx.base[2]);
    s_ctx.dc_shift_g = shift;
    if (shift > th_dc) {
        if (!s_ctx.j2 && cooldown_ok(now)) {
            s_ctx.j2 = true;
            App_Alarm_Post(EV_VIB_J2, shift, 1u);
            App_Log_Push(EV_VIB_J2, shift, 1u);
        }
    } else {
        s_ctx.j2 = false;
    }

    /* J3：10s 滑窗短事件计数（300ms 去抖） */
    if (dmax > (th_dc * 0.5f)) {
        if ((now - s_ctx.last_short_ms) > 300u) {
            push_event(now);
            s_ctx.last_short_ms = now;
        }
    }
    s_ctx.events_10s = (uint8_t)ring_count_events(now);
    if (s_ctx.events_10s >= TH_EVENT_COUNT) {
        if (!s_ctx.j3 && cooldown_ok(now)) {
            s_ctx.j3 = true;
            App_Alarm_Post(EV_VIB_J3, (float)s_ctx.events_10s, 2u);
            App_Log_Push(EV_VIB_J3, (float)s_ctx.events_10s, 2u);
        }
    } else {
        s_ctx.j3 = false;
    }
}

/* ---------- 微环境：滑窗最小二乘 ---------- */
static void env_fit(float *dtdt_per_min, float *drhdt_per_min)
{
    uint32_t i, n = s_env_cnt;
    uint32_t start;
    double sx = 0, sy = 0, sxx = 0, sxy = 0, srh = 0, srhx = 0;
    double kt, krh;
    uint32_t t0;
    float dt_min;

    *dtdt_per_min = 0.0f;
    *drhdt_per_min = 0.0f;
    if (n < ENV_MIN_FIT) {
        return;
    }
    if (n > ENV_RING_LEN) n = ENV_RING_LEN;

    start = (s_env_idx + ENV_RING_LEN - n) % ENV_RING_LEN;
    t0 = s_env_ts[start];

    for (i = 0; i < n; i++) {
        uint32_t k = (start + i) % ENV_RING_LEN;
        double x = (double)(s_env_ts[k] - t0) / 60000.0;  /* 分钟 */
        sy += s_env_hist[k].temp_c;
        srh += s_env_hist[k].rh;
        sx += x;
        sxx += x * x;
        sxy += x * s_env_hist[k].temp_c;
        srhx += x * s_env_hist[k].rh;
    }
    dt_min = 1.0f;
    {
        double den = (double)n * sxx - sx * sx;
        if (den > 1e-9) {
            kt = ((double)n * sxy - sx * sy) / den;
            krh = ((double)n * srhx - sx * srh) / den;
            *dtdt_per_min = (float)kt;
            *drhdt_per_min = (float)krh;
        }
    }
    (void)dt_min;
}

static void env_poll(uint32_t now)
{
    env_sample_t env;

    if (++s_env_div < ENV_DIV) {
        return;
    }
    s_env_div = 0;
    if (SHT30_Read(&env) != 0) {
        return;
    }
    s_ctx.temp_c = env.temp_c;
    s_ctx.rh = env.rh;

    s_env_hist[s_env_idx] = env;
    s_env_ts[s_env_idx] = now;
    s_env_idx = (s_env_idx + 1u) % ENV_RING_LEN;
    if (s_env_cnt < ENV_RING_LEN) s_env_cnt++;

    env_fit(&s_ctx.dtdt, &s_ctx.drhdt);
    if (absf(s_ctx.dtdt) > TH_DTDT_C_PER_MIN || absf(s_ctx.drhdt) > TH_DRHDT_PER_MIN) {
        if (cooldown_ok(now)) {
            App_Alarm_Post(EV_ENV_ABNORMAL, s_ctx.dtdt, 1u);
            App_Log_Push(EV_ENV_ABNORMAL, s_ctx.dtdt, 1u);
        }
    }
}

/* ---------- PIR / 干簧管 ---------- */
static void io_poll(uint32_t now)
{
    bool pir = (HAL_GPIO_ReadPin(PIR_GPIO_Port, PIR_Pin) == GPIO_PIN_SET);
    bool reed_closed = (HAL_GPIO_ReadPin(REED_GPIO_Port, REED_Pin) == GPIO_PIN_RESET);

    /* 人体红外：高电平有效，50ms 去抖，10s 冷却 */
    if (pir == s_ctx.pir_prev) {
        if (s_ctx.pir_stable_ms < 50u) s_ctx.pir_stable_ms += 5u;
        if (s_ctx.pir_stable_ms == 50u && pir) {
            if ((now - s_ctx.last_pir_ms) > PIR_COOLDOWN_MS) {
                s_ctx.last_pir_ms = now;
                App_Alarm_Post(EV_PIR, 1.0f, 1u);
                App_Log_Push(EV_PIR, 1.0f, 1u);
            }
            s_ctx.pir_stable_ms = 51u;   /* 锁存，等信号回落再复位 */
        }
    } else {
        s_ctx.pir_prev = pir;
        s_ctx.pir_stable_ms = 0u;
    }

    /* 干簧管：闭合(低) -> 开柜(高)，100ms 去抖 */
    if (reed_closed == s_ctx.reed_prev) {
        if (s_ctx.reed_stable_ms < 100u) s_ctx.reed_stable_ms += 5u;
        if (s_ctx.reed_stable_ms == 100u && !reed_closed) {
            App_Alarm_Post(EV_REED_OPEN, 1.0f, 1u);
            App_Log_Push(EV_REED_OPEN, 1.0f, 1u);
            s_ctx.reed_stable_ms = 101u;
        }
    } else {
        s_ctx.reed_prev = reed_closed;
        s_ctx.reed_stable_ms = 0u;
    }
}

/* ---------- OLED ---------- */
static void ui_poll(uint32_t now)
{
    static uint32_t last_mode_ms = 0;
    sys_mode_t mode = App_Mode_Get();
    const char *mode_s = (mode == SYS_MODE_OPEN) ? "OPEN" : "CLOSED";

    if (++s_ui_div < UI_DIV) {
        return;
    }
    s_ui_div = 0;
    if ((now - last_mode_ms) > 1000u) {
        last_mode_ms = now;
        OLED_Printf(0, "MuseumGuard F411");
        OLED_Printf(1, "MODE:%s%s", mode_s, App_Alarm_IsActive() ? " !ALM" : "");
    }
    OLED_Printf(3, "T:%.1fC RH:%.0f%%", s_ctx.temp_c, s_ctx.rh);
    OLED_Printf(4, "dT:%.2f dRH:%.1f", s_ctx.dtdt, s_ctx.drhdt);
    OLED_Printf(5, "A:%.2f P:%.2f g", s_ctx.ax, s_ctx.peak_g);
    OLED_Printf(6, "J1:%d J2:%d J3:%d N:%u",
                (int)s_ctx.j1, (int)s_ctx.j2, (int)s_ctx.j3, s_ctx.events_10s);
    OLED_Printf(7, "Shift:%.3f g", s_ctx.dc_shift_g);
}

/* ---------- 任务主体 ---------- */
void App_Monitor_Task(void *argument)
{
    mpu_sample_t fifo[FIFO_MAX_SAMPLES];
    int n, i;
    uint32_t now;

    (void)argument;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_PERIOD_MS));
        now = HAL_GetTick();

        /* 一次任务周期内把 FIFO 排空（200Hz 下 5ms 通常 1~2 个样本） */
        do {
            n = MPU6050_ReadFIFO(fifo, FIFO_MAX_SAMPLES);
            for (i = 0; i < n; i++) {
                process_sample(&fifo[i], now);
            }
        } while (n == (int)FIFO_MAX_SAMPLES);

        io_poll(now);
        Key_Poll_LongPress();
        env_poll(now);
        ui_poll(now);

        /* 状态快照，供上报/显示读取 */
        if (n > 0) {
            const mpu_sample_t *last = &fifo[n - 1];
            s_state.ax = last->ax;
            s_state.ay = last->ay;
            s_state.az = last->az;
        }
        s_state.peak_g = s_ctx.peak_g;
        s_state.daxis_g = s_ctx.dc_shift_g;
        s_state.temp_c = s_ctx.temp_c;
        s_state.rh = s_ctx.rh;
        s_state.dtdt = s_ctx.dtdt;
        s_state.drhdt = s_ctx.drhdt;
        s_state.short_events = s_ctx.events_10s;
        s_state.j1 = s_ctx.j1;
        s_state.j2 = s_ctx.j2;
        s_state.j3 = s_ctx.j3;
    }
}
