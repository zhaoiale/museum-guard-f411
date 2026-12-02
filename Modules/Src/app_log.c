/**
  ******************************************************************************
  * @file    app_log.c
  * @brief   报警 Flash 环形日志 + 模式掉电保持
  * @note    使用 Flash 扇区 3（0x0800C000，16KB），128 条 × 24B，写满整扇区擦除后重来
  ******************************************************************************
  */
#include "board.h"
#include "app_log.h"

#include <string.h>

#define LOG_FLASH_ADDR    0x0800C000u   /* 扇区 3（16KB），避开 0x08000000~0x08008000 的代码区 */
#define LOG_FLASH_SECTOR  FLASH_SECTOR_3
#define LOG_MAGIC         0x4D474C52u   /* 'MGLR' */
#define MODE_MAGIC        0x4D47u

typedef struct {
    uint32_t magic;
    uint32_t idx;
    uint32_t ts_ms;
    uint16_t ev;
    uint8_t  level;
    uint8_t  rsv;
    float    value;
    uint32_t crc;
} flash_rec_t;

static uint32_t s_next;    /* 下一个可写槽位 */
static uint32_t s_count;   /* 有效记录条数 */

static uint32_t rec_crc(const flash_rec_t *r)
{
    uint32_t v = r->magic ^ r->idx ^ r->ts_ms ^ ((uint32_t)r->ev << 16)
                ^ ((uint32_t)r->level << 8) ^ (uint32_t)(r->value * 1000.0f);
    return v;
}

static bool rec_valid(const flash_rec_t *r, uint32_t slot)
{
    return (r->magic == LOG_MAGIC) && (r->idx == slot) && (r->crc == rec_crc(r));
}

static int flash_erase_log_sector(void)
{
    FLASH_EraseInitTypeDef init;
    uint32_t err = 0;

    init.TypeErase = FLASH_TYPEERASE_SECTORS;
    init.Sector = LOG_FLASH_SECTOR;
    init.NbSectors = 1;
    init.VoltageRange = FLASH_VOLTAGE_RANGE_3;

    if (HAL_FLASHEx_Erase(&init, &err) != HAL_OK) {
        return -1;
    }
    return 0;
}

static int flash_write_rec(uint32_t slot, const flash_rec_t *r)
{
    const uint32_t *src = (const uint32_t *)r;
    uint32_t addr = LOG_FLASH_ADDR + slot * sizeof(flash_rec_t);
    uint32_t i;

    for (i = 0; i < (sizeof(flash_rec_t) / 4u); i++) {
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr + i * 4u, src[i]) != HAL_OK) {
            return -1;
        }
    }
    return 0;
}

int App_Log_Init(void)
{
    const flash_rec_t *base = (const flash_rec_t *)LOG_FLASH_ADDR;
    uint32_t i, max_idx = 0;
    bool any = false;

    s_count = 0;
    s_next = 0;

    for (i = 0; i < APP_LOG_CAP; i++) {
        if (rec_valid(&base[i], i)) {
            s_count++;
            if (!any) {
                max_idx = i;
                any = true;
            } else if (i > max_idx) {
                max_idx = i;
            }
        }
    }
    if (any) {
        s_next = (max_idx + 1u) % APP_LOG_CAP;
    }
    return 0;
}

uint32_t App_Log_Count(void)
{
    return s_count;
}

int App_Log_Push(app_evt_id_t ev, float value, uint8_t level)
{
    flash_rec_t rec;

    memset(&rec, 0, sizeof(rec));
    rec.magic = LOG_MAGIC;
    rec.idx = s_next;
    rec.ts_ms = HAL_GetTick();
    rec.ev = (uint16_t)ev;
    rec.level = level;
    rec.value = value;
    rec.crc = rec_crc(&rec);

    HAL_FLASH_Unlock();

    if (s_next == 0u && s_count > 0u) {
        if (flash_erase_log_sector() != 0) {
            HAL_FLASH_Lock();
            return -1;
        }
        s_count = 0;
    }
    if (flash_write_rec(s_next, &rec) != 0) {
        HAL_FLASH_Lock();
        return -1;
    }
    HAL_FLASH_Lock();

    s_next = (s_next + 1u) % APP_LOG_CAP;
    if (s_count < APP_LOG_CAP) {
        s_count++;
    }
    return 0;
}

int App_Log_Read(uint32_t back_index, app_log_rec_t *out)
{
    const flash_rec_t *base = (const flash_rec_t *)LOG_FLASH_ADDR;
    uint32_t slot;

    if (out == NULL || back_index >= s_count || s_count == 0u) {
        return -1;
    }
    slot = (s_next + APP_LOG_CAP - 1u - back_index) % APP_LOG_CAP;
    if (!rec_valid(&base[slot], slot)) {
        return -1;
    }
    out->idx = slot;
    out->ev = (app_evt_id_t)base[slot].ev;
    out->level = base[slot].level;
    out->value = base[slot].value;
    out->ts_ms = base[slot].ts_ms;
    return 0;
}

/* ---------- 模式掉电保持 ---------- */
static void bkp_prepare(void)
{
    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_RTC_ENABLE();   /* 保证 APB 侧能稳定读写 RTC 备份寄存器 */
}

int App_Mode_Save(sys_mode_t mode)
{
    bkp_prepare();
    RTC->BKP0R = ((uint32_t)MODE_MAGIC << 16) | (uint32_t)mode;
    return 0;
}

sys_mode_t App_Mode_Restore(void)
{
    uint32_t v;

    bkp_prepare();
    v = RTC->BKP0R;
    if ((v >> 16) == MODE_MAGIC) {
        uint32_t m = v & 0xFFFFu;
        if (m == (uint32_t)SYS_MODE_OPEN || m == (uint32_t)SYS_MODE_CLOSED) {
            return (sys_mode_t)m;
        }
    }
    return SYS_MODE_CLOSED;
}

bool App_Mode_IsStored(void)
{
    uint32_t v = RTC->BKP0R;
    return ((v >> 16) == MODE_MAGIC);
}
