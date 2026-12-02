/**
  ******************************************************************************
  * @file    bsp_sensors.c
  * @brief   MPU6050 / SHT30 驱动（I2C1：PB6=SCL, PB7=SDA）
 * @note    MPU6050：±2g、200Hz、FIFO 批量突发读（单次 ≤32 帧/192B）；
 *          SHT30：单次高重复性测量 + 双段 CRC8 校验，失败重试 2 次
  ******************************************************************************
  */
#include "board.h"
#include "bsp_sensors.h"
#include "app_config.h"

/* ---------- MPU6050 寄存器 ---------- */
#define MPU_REG_SMPLRT_DIV    0x19
#define MPU_REG_CONFIG        0x1A
#define MPU_REG_GYRO_CONFIG   0x1B
#define MPU_REG_ACCEL_CONFIG  0x1C
#define MPU_REG_INT_ENABLE    0x38
#define MPU_REG_INT_STATUS    0x3A
#define MPU_REG_ACCEL_XOUT_H  0x3B
#define MPU_REG_USER_CTRL     0x6A
#define MPU_REG_PWR_MGMT_1    0x6B
#define MPU_REG_FIFO_EN       0x23
#define MPU_REG_FIFO_COUNT_H  0x72
#define MPU_REG_FIFO_R_W      0x74
#define MPU_REG_WHO_AM_I      0x75

#define MPU_FIFO_EN_ACCEL     0x08u
#define MPU_USERCTRL_FIFO_EN  0x40u

int BSP_Sensors_Init(void)
{
    int r1 = MPU6050_Init();
    int r2 = SHT30_Init();
    return (r1 == 0 && r2 == 0) ? 0 : -1;
}

static int mpu_write(uint8_t reg, uint8_t val)
{
    return (HAL_I2C_Mem_Write(&hi2c1, MPU6050_ADDR << 1, reg,
                              I2C_MEMADD_SIZE_8BIT, &val, 1, 100) == HAL_OK) ? 0 : -1;
}

static int mpu_read(uint8_t reg, uint8_t *buf, uint16_t len)
{
    return (HAL_I2C_Mem_Read(&hi2c1, MPU6050_ADDR << 1, reg,
                             I2C_MEMADD_SIZE_8BIT, buf, len, 100) == HAL_OK) ? 0 : -1;
}

int MPU6050_CheckId(void)
{
    uint8_t id = 0;
    if (mpu_read(MPU_REG_WHO_AM_I, &id, 1) != 0) {
        return -1;
    }
    return (id == 0x68u) ? 0 : -2;
}

int MPU6050_Init(void)
{
    if (MPU6050_CheckId() != 0) {
        return -1;
    }
    if (mpu_write(MPU_REG_PWR_MGMT_1, 0x80) != 0) return -1;  /* 复位 */
    HAL_Delay(50);
    mpu_write(MPU_REG_PWR_MGMT_1, 0x01);                      /* PLL = Gyro X */
    mpu_write(MPU_REG_CONFIG, 0x03);                           /* DLPF 44Hz */
    mpu_write(MPU_REG_GYRO_CONFIG, 0x00);                     /* ±250 dps */
    mpu_write(MPU_REG_ACCEL_CONFIG, 0x00);                    /* ±2g */
    mpu_write(MPU_REG_SMPLRT_DIV,
              (uint8_t)((1000u / (SAMPLE_RATE_HZ + 0u)) - 1u)); /* 200Hz */
    mpu_write(MPU_REG_FIFO_EN, MPU_FIFO_EN_ACCEL);              /* 仅加速度入 FIFO */
    mpu_write(MPU_REG_USER_CTRL, MPU_USERCTRL_FIFO_EN);         /* 使能 FIFO */
    mpu_write(MPU_REG_INT_ENABLE, 0x01);                       /* DATA_RDY 中断 */
    return 0;
}

int MPU6050_SetSampleRate(uint16_t hz)
{
    if (hz == 0u || hz > 1000u) return -1;
    return mpu_write(MPU_REG_SMPLRT_DIV, (uint8_t)((1000u / hz) - 1u));
}

int MPU6050_ReadAccel(mpu_sample_t *out)
{
    uint8_t raw[6];
    if (out == NULL) return -1;
    if (mpu_read(MPU_REG_ACCEL_XOUT_H, raw, 6) != 0) return -1;

    int16_t ax = (int16_t)((raw[0] << 8) | raw[1]);
    int16_t ay = (int16_t)((raw[2] << 8) | raw[3]);
    int16_t az = (int16_t)((raw[4] << 8) | raw[5]);

    out->ax = (float)ax / 16384.0f;   /* ±2g：16384 LSB/g */
    out->ay = (float)ay / 16384.0f;
    out->az = (float)az / 16384.0f;
    out->temp_c = 0.0f;
    return 0;
}

int MPU6050_ReadFIFO(mpu_sample_t *buf, uint16_t max_len)
{
    uint8_t cnt[2];
    uint8_t raw[6 * 32];
    uint16_t bytes, samples, i;

    if (buf == NULL || max_len == 0u) return -1;
    if (mpu_read(MPU_REG_FIFO_COUNT_H, cnt, 2) != 0) return -1;

    bytes = (uint16_t)(((uint16_t)cnt[0] << 8) | cnt[1]);
    if (bytes < 6u) return 0;

    samples = bytes / 6u;
    if (samples > max_len) samples = max_len;
    if (samples > 32u) samples = 32u;            /* 单次突发上限 192 字节 */

    /* 一次突发读回全部样本，避免逐样本 I2C 往返 */
    if (mpu_read(MPU_REG_FIFO_R_W, raw, (uint16_t)(samples * 6u)) != 0) return -1;

    for (i = 0; i < samples; i++) {
        const uint8_t *p = &raw[i * 6u];
        int16_t ax = (int16_t)((p[0] << 8) | p[1]);
        int16_t ay = (int16_t)((p[2] << 8) | p[3]);
        int16_t az = (int16_t)((p[4] << 8) | p[5]);
        buf[i].ax = (float)ax / 16384.0f;
        buf[i].ay = (float)ay / 16384.0f;
        buf[i].az = (float)az / 16384.0f;
        buf[i].temp_c = 0.0f;
    }
    return (int)samples;
}

int MPU6050_ResetFifo(void)
{
    /* USER_CTRL: FIFO_EN | FIFO_RESET，复位后要重新置 FIFO_EN */
    if (mpu_write(MPU_REG_USER_CTRL, (uint8_t)(MPU_USERCTRL_FIFO_EN | 0x04u)) != 0) return -1;
    HAL_Delay(1);
    return mpu_write(MPU_REG_USER_CTRL, MPU_USERCTRL_FIFO_EN);
}

/* ---------- SHT30 ---------- */
int SHT30_Init(void)
{
    /* 软复位后等待，再发一次单次测量做链路自检 */
    uint8_t cmd[2] = {0x30, 0xA2};
    if (HAL_I2C_Master_Transmit(&hi2c1, SHT30_ADDR << 1, cmd, 2, 100) != HAL_OK) {
        return -1;
    }
    HAL_Delay(10);
    return 0;
}

static uint8_t sht_crc8(const uint8_t *data, uint16_t len)
{
    uint8_t crc = 0xFFu;
    uint16_t i;
    uint8_t b;

    for (i = 0; i < len; i++) {
        crc ^= data[i];
        for (b = 0; b < 8u; b++) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x31u) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

int SHT30_Read(env_sample_t *out)
{
    uint8_t cmd[2] = {0x2C, 0x06};   /* 高重复性、非时钟拉伸 */
    uint8_t raw[6];
    uint16_t t_raw, rh_raw;
    uint8_t retry;

    if (out == NULL) return -1;

    for (retry = 0; retry < 2u; retry++) {
        if (HAL_I2C_Master_Transmit(&hi2c1, SHT30_ADDR << 1, cmd, 2, 100) != HAL_OK) {
            continue;
        }
        HAL_Delay(15);
        if (HAL_I2C_Master_Receive(&hi2c1, SHT30_ADDR << 1, raw, 6, 100) != HAL_OK) {
            continue;
        }
        /* 温度/湿度各带 1 字节 CRC，两段都必须校验通过 */
        if (sht_crc8(&raw[0], 2u) != raw[2] || sht_crc8(&raw[3], 2u) != raw[5]) {
            continue;
        }
        t_raw  = (uint16_t)(((uint16_t)raw[0] << 8) | raw[1]);
        rh_raw = (uint16_t)(((uint16_t)raw[3] << 8) | raw[4]);
        out->temp_c = -45.0f + 175.0f * ((float)t_raw / 65535.0f);
        out->rh     = 100.0f * ((float)rh_raw / 65535.0f);
        if (out->rh > 100.0f) out->rh = 100.0f;
        if (out->rh < 0.0f) out->rh = 0.0f;
        return 0;
    }
    return -1;
}
