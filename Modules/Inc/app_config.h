/**
  ******************************************************************************
  * @file    app_config.h
  * @brief   系统参数集中配置（阈值均为初值，需上柜标定）
  ******************************************************************************
  */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* ---------- 采样 ---------- */
#define SAMPLE_RATE_HZ            200u    /* MPU6050 FIFO 采样率 */
#define SAMPLE_PERIOD_MS          5u

/* ---------- 微动判据 J1/J2/J3（初值，待标定） ---------- */
#define TH_PEAK_G                 0.08f   /* 单轴峰值加速度阈值 (g) */
#define TH_DURATION_MS            800u    /* 持续抖动时长阈值 */
#define TH_DC_SHIFT_G             0.05f   /* 静态姿态偏移阈值 (g) */
#define TH_EVENT_COUNT            5u      /* 10s 滑窗内短事件数阈值 */
#define WINDOW_10S_MS             10000u

/* ---------- 双模式 ---------- */
#define OPEN_THRESHOLD_K          2.0f    /* 开馆阈值 = k × 闭馆阈值 */
#define MODE_LONG_PRESS_MS        3000u   /* 长按 3s 切换模式（短按 = 就地静音） */
#define ALARM_HOLD_MS             120000u /* 声光自动复位；期间新事件可再次触发 */

/* ---------- 微环境（SHT30） ---------- */
#define ENV_PERIOD_MS             500u    /* 2Hz */
#define ENV_FIT_WINDOW_MS         120000u /* 2min 滑窗线性拟合 */
#define TH_DTDT_C_PER_MIN         2.0f
#define TH_DRHDT_PER_MIN          8.0f
#define ENV_TEMP_MIN_C            15.0f
#define ENV_TEMP_MAX_C            26.0f
#define ENV_RH_MIN                35.0f
#define ENV_RH_MAX                65.0f

/* ---------- 通信 ---------- */
#define WIFI_SSID                 "museum-ap"
#define WIFI_PASS                 "12345678"
#define MQTT_HOST                 "192.168.4.1"
#define MQTT_PORT                 1883
#define MQTT_CLIENT_ID            "museum001"
#define TOPIC_TELEM               "museum001/telem"
#define TOPIC_ALARM               "museum001/alarm"
#define TOPIC_CMD                 "museum001/cmd"
#define TOPIC_STATUS              "museum001/status"
#define TELEM_PERIOD_MS           30000u
#define AT_MAX_PAYLOAD            256u

/* ---------- 可靠性 ---------- */
#define MODE_LOCKOUT_MS           500u    /* 状态转换互锁冻结 */
#define ACK_TIMEOUT_MS            3000u   /* 双向确认超时，未回执重发 */
#define FLASH_LOG_DEPTH           128u    /* 报警环形日志深度 */

#endif /* APP_CONFIG_H */
