/**
  ******************************************************************************
  * @file    bsp_sensors.h
  * @brief   传感器层：MPU6050（微动）+ SHT30（微环境）
  ******************************************************************************
  */
#ifndef BSP_SENSORS_H
#define BSP_SENSORS_H

#include <stdint.h>

#define MPU6050_ADDR      0x68u
#define SHT30_ADDR        0x44u

typedef struct {
    float ax;      /* g */
    float ay;
    float az;
    float temp_c;  /* 片上温度，仅参考 */
} mpu_sample_t;

typedef struct {
    float temp_c;
    float rh;      /* 相对湿度 %RH */
} env_sample_t;

int  MPU6050_Init(void);
int  MPU6050_CheckId(void);
int  MPU6050_SetSampleRate(uint16_t hz);
int  MPU6050_ReadAccel(mpu_sample_t *out);
/* FIFO 批量读取，返回样本数；0 表示暂无数据，<0 表示错误 */
int  MPU6050_ReadFIFO(mpu_sample_t *buf, uint16_t max_len);
/* 清空 FIFO 并重新使能（上电基线采样后调用，丢掉启动期的陈旧帧） */
int  MPU6050_ResetFifo(void);

int  SHT30_Init(void);
int  SHT30_Read(env_sample_t *out);

#endif /* BSP_SENSORS_H */
