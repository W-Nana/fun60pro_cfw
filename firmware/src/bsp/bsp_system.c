/*
 * Artery AT32F405 系統時脈、SysTick、UID、安全 Bootloader 回退與 EFC Flash 驅動
 */

#include "at32f402_405.h"
#include "bsp.h"

#include <string.h>

/* AT32F405 內建 96-bit UID 位址與原廠 Boot Mailbox 魔術字 */
#define AT32_UID_BASE 0x1FFFF7E8UL
#define CFW_BOOT_MAILBOX_MAGIC 0x55AA55AAUL

/* EFC 暫存器位址（已於 2304_v309 反組譯與 safe_probe 實機驗證） */
#define EFC_UNLOCK (*(volatile uint32_t *)0x40023C04UL)
#define EFC_STS (*(volatile uint32_t *)0x40023C0CUL)
#define EFC_CTRL (*(volatile uint32_t *)0x40023C10UL)
#define EFC_ADDR (*(volatile uint32_t *)0x40023C14UL)

#define EFC_UNLOCK_KEY1 0x45670123UL
#define EFC_UNLOCK_KEY2 0xCDEF89ABUL
#define EFC_STS_OBF (1UL << 0)
#define EFC_CTRL_FPRGM (1UL << 0)
#define EFC_CTRL_SECERS (1UL << 1)
#define EFC_CTRL_ERSTR (1UL << 6)
#define EFC_CTRL_OPLK (1UL << 7)

#ifndef CFW_AUTO_FALLBACK_TIMEOUT_MS
#define CFW_AUTO_FALLBACK_TIMEOUT_MS 0UL
#endif

static volatile uint32_t g_millis = 0UL;
static volatile bool g_fallback_disarmed = false;

/* CMSIS 系統時脈全域變數（免除官方 system_at32f402_405.c 之 64-bit 除法依賴） */
unsigned int system_core_clock = 8000000U;

void bsp_disarm_auto_fallback(void) {
    g_fallback_disarmed = true;
}

void system_core_clock_update(void) {
    switch (crm_sysclk_switch_status_get()) {
    case CRM_SCLK_HEXT:
        system_core_clock = HEXT_VALUE;
        break;
    case CRM_SCLK_PLL:
        /* 12 MHz HEXT * 72 / 1 / 4 = 216 MHz */
        system_core_clock = 216000000UL;
        break;
    case CRM_SCLK_HICK:
    default:
        system_core_clock = HICK_VALUE;
        break;
    }
}

void SysTick_Handler(void) {
    g_millis++;
#if CFW_AUTO_FALLBACK_TIMEOUT_MS > 0UL
    /* 中斷層級無條件看門狗：即便主迴圈阻塞，逾時仍強制寫回 Boot Mailbox 退回 3151:502A */
    if (!g_fallback_disarmed && g_millis >= CFW_AUTO_FALLBACK_TIMEOUT_MS) {
        bsp_enter_ry_bootloader();
    }
#endif
}

uint32_t bsp_millis(void) {
    return g_millis;
}

uint32_t bsp_cycles(void) {
    return DWT->CYCCNT;
}

uint32_t bsp_cycles_to_us(uint32_t cycles) {
    /* 216 MHz 編譯期常數除法會被最佳化為單次乘法右移 */
    return cycles / 216UL;
}

void bsp_delay_cycles(uint32_t cycles) {
    uint32_t start = DWT->CYCCNT;
    while ((DWT->CYCCNT - start) < cycles) {
        __NOP();
    }
}

void bsp_delay_ms(uint32_t ms) {
    uint32_t start = g_millis;
    while ((g_millis - start) < ms) {
        __asm__ volatile("nop");
    }
}

void usb_delay_ms(uint32_t ms) {
    bsp_delay_ms(ms);
}

void usb_delay_us(uint32_t us) {
    bsp_delay_cycles(us * 216UL);
}

void bsp_system_init(void) {
    nvic_priority_group_config(NVIC_PRIORITY_GROUP_4);

    /* 重置 CRM 並配置 216 MHz SYSCLK（12 MHz HEXT * 72 / 1 / 4，PLLU /18 = 48 MHz） */
    crm_reset();
    flash_psr_set(FLASH_WAIT_CYCLE_6);
    crm_periph_clock_enable(CRM_PWC_PERIPH_CLOCK, TRUE);
    pwc_ldo_output_voltage_set(PWC_LDO_OUTPUT_1V3);

    crm_clock_source_enable(CRM_CLOCK_SOURCE_HEXT, TRUE);
    while (crm_hext_stable_wait() == ERROR) {
    }

    crm_pll_config(CRM_PLL_SOURCE_HEXT, 72U, 1U, CRM_PLL_FP_4);
    crm_pllu_div_set(CRM_PLL_FU_18);
    crm_clock_source_enable(CRM_CLOCK_SOURCE_PLL, TRUE);
    while (crm_flag_get(CRM_PLL_STABLE_FLAG) != SET) {
    }

    crm_ahb_div_set(CRM_AHB_DIV_1);
    crm_apb2_div_set(CRM_APB2_DIV_1);
    crm_apb1_div_set(CRM_APB1_DIV_2);

    crm_auto_step_mode_enable(TRUE);
    crm_sysclk_switch(CRM_SCLK_PLL);
    while (crm_sysclk_switch_status_get() != CRM_SCLK_PLL) {
    }
    crm_auto_step_mode_enable(FALSE);

    system_core_clock_update();

    /* 啟用 Cortex-M4 DWT 週期計數器（4.6 ns 解析度，供極速掃描穩定延遲與 1 µs 效能遙測） */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0UL;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    /* 設定 1 kHz SysTick（每 1 ms 中斷一次） */
    SysTick_Config(system_core_clock / 1000UL);
}

void bsp_read_mcu_uid(uint8_t out_uid[12]) {
    if (out_uid == NULL) {
        return;
    }
    const volatile uint8_t *src = (const volatile uint8_t *)AT32_UID_BASE;
    for (uint32_t i = 0U; i < 12U; ++i) {
        out_uid[i] = src[i];
    }
}

uint16_t bsp_read_factory_hall_span(uint8_t site) {
    /* 純唯讀檢視 0x08032000（靜止基準頁）與 0x08032800（滿行程底值頁），絕不擦寫 */
    if (site >= 126U) {
        return 0U;
    }
    const volatile uint8_t *base_page = (const volatile uint8_t *)CFW_STORAGE_CAL_PROTECT_START;
    const volatile uint8_t *bot_page =
        (const volatile uint8_t *)(CFW_STORAGE_CAL_PROTECT_START + 0x800UL);
    if (base_page[0x7FEU] != 0x55U || base_page[0x7FFU] != 0xAAU || bot_page[0x7FEU] != 0x55U ||
        bot_page[0x7FFU] != 0xAAU) {
        return 0U;
    }
    uint32_t off = (uint32_t)site * 2U;
    uint16_t base_val = (uint16_t)((uint16_t)base_page[off] | ((uint16_t)base_page[off + 1U] << 8));
    uint16_t bot_val = (uint16_t)((uint16_t)bot_page[off] | ((uint16_t)bot_page[off + 1U] << 8));
    uint16_t span = 0U;
#if CFW_HALL_PRESS_DECREASES
    if (base_val > bot_val) {
        span = (uint16_t)(base_val - bot_val);
    }
#else
    if (bot_val > base_val) {
        span = (uint16_t)(bot_val - base_val);
    }
#endif
    /* 過濾無效或異常校準值，僅接受合理 12-bit 霍爾行程跨度（200..2200） */
    if (span < 200U || span > 2200U) {
        return 0U;
    }
    return span;
}

static void efc_wait_idle(void) {
    uint32_t timeout = 0x00200000UL;
    while (((EFC_STS & EFC_STS_OBF) != 0UL) && (timeout > 0UL)) {
        timeout--;
    }
}

void bsp_enter_ry_bootloader(void) {
    __disable_irq();

    EFC_UNLOCK = EFC_UNLOCK_KEY1;
    EFC_UNLOCK = EFC_UNLOCK_KEY2;
    efc_wait_idle();

    /* 僅擦寫 Boot Mailbox 0x08004800，絕不觸碰任何使用者設定或出廠校準區 */
    for (uint32_t attempt = 0UL; attempt < 8UL; ++attempt) {
        if (*(volatile uint32_t *)CFW_MEM_BOOT_MAILBOX_ADDR == CFW_BOOT_MAILBOX_MAGIC) {
            break;
        }
        EFC_CTRL |= EFC_CTRL_SECERS;
        EFC_ADDR = CFW_MEM_BOOT_MAILBOX_ADDR;
        EFC_CTRL |= EFC_CTRL_ERSTR;
        efc_wait_idle();
        EFC_CTRL &= ~EFC_CTRL_SECERS;

        EFC_CTRL |= EFC_CTRL_FPRGM;
        *(volatile uint32_t *)CFW_MEM_BOOT_MAILBOX_ADDR = CFW_BOOT_MAILBOX_MAGIC;
        efc_wait_idle();
        EFC_CTRL &= ~EFC_CTRL_FPRGM;
    }

    EFC_CTRL |= EFC_CTRL_OPLK;
    __DSB();
    NVIC_SystemReset();
    for (;;) {
        __NOP();
    }
}

/* ---- 具硬體安全紅線檢查的 EFC Flash 操作介面 ---- */

static int efc_read(uint32_t addr, uint8_t *buf, size_t len, void *user_ctx) {
    (void)user_ctx;
    if (buf == NULL || addr < 0x08000000UL || ((uint64_t)addr + (uint64_t)len) > 0x08040000ULL) {
        return -1;
    }
    memcpy(buf, (const void *)addr, len);
    return 0;
}

static int efc_erase_sector(uint32_t addr, void *user_ctx) {
    (void)user_ctx;
    /* 硬體層二次防線：嚴禁擦除 Bootloader、App Slot 或 0x08032000 出廠校準區 */
    if ((addr % CFW_STORAGE_SECTOR_SIZE) != 0UL ||
        !cfw_storage_range_is_safe(addr, CFW_STORAGE_SECTOR_SIZE)) {
        return -1;
    }
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    EFC_UNLOCK = EFC_UNLOCK_KEY1;
    EFC_UNLOCK = EFC_UNLOCK_KEY2;
    efc_wait_idle();

    EFC_CTRL |= EFC_CTRL_SECERS;
    EFC_ADDR = addr;
    EFC_CTRL |= EFC_CTRL_ERSTR;
    efc_wait_idle();
    EFC_CTRL &= ~EFC_CTRL_SECERS;

    EFC_CTRL |= EFC_CTRL_OPLK;
    __set_PRIMASK(primask);
    return 0;
}

static int efc_write_words(uint32_t addr, const uint32_t *words, size_t word_count,
                           void *user_ctx) {
    (void)user_ctx;
    if (words == NULL || (addr % 4UL) != 0UL || !cfw_storage_range_is_safe(addr, word_count * 4U)) {
        return -1;
    }
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    EFC_UNLOCK = EFC_UNLOCK_KEY1;
    EFC_UNLOCK = EFC_UNLOCK_KEY2;
    efc_wait_idle();

    for (size_t i = 0U; i < word_count; ++i) {
        EFC_CTRL |= EFC_CTRL_FPRGM;
        *(volatile uint32_t *)(addr + (uint32_t)(i * 4U)) = words[i];
        efc_wait_idle();
        EFC_CTRL &= ~EFC_CTRL_FPRGM;
    }

    EFC_CTRL |= EFC_CTRL_OPLK;
    __set_PRIMASK(primask);
    return 0;
}

static const cfw_flash_ops_t g_efc_flash_ops = {
    .read = efc_read,
    .erase_sector = efc_erase_sector,
    .write_words = efc_write_words,
    .user_ctx = NULL,
};

const cfw_flash_ops_t *bsp_flash_ops(void) {
    return &g_efc_flash_ops;
}

/* Clang -nostdlib 裸機模式極簡標準記憶體函式墊片 */
#if defined(__clang__) && !defined(__HOST_BUILD__)
void *memset(void *dst, int c, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = (uint8_t)c;
    }
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0U; i < n; ++i) {
        if (pa[i] != pb[i]) {
            return (int)pa[i] - (int)pb[i];
        }
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0U;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

/* ARM EABI 結構體複製與清零墊片（供 Clang -nostdlib 連結） */
void __aeabi_memcpy(void *dst, const void *src, size_t n) {
    (void)memcpy(dst, src, n);
}

void __aeabi_memcpy4(void *dst, const void *src, size_t n) {
    (void)memcpy(dst, src, n);
}

void __aeabi_memclr(void *dst, size_t n) {
    (void)memset(dst, 0, n);
}

void __aeabi_memclr4(void *dst, size_t n) {
    (void)memset(dst, 0, n);
}

void __aeabi_memset(void *dst, size_t n, int c) {
    (void)memset(dst, c, n);
}
#endif
