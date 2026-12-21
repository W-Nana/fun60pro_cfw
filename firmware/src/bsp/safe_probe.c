/*
 * MonsGeek FUN60 Pro（Artery AT32F405 / RY5088）最小安全寫入回退探針韌體（safe_probe）
 *
 * 用途：
 *   驗證自定義程式碼可透過原廠 RY Bootloader (3151:502A) 安全寫入 App Slot (0x08005200)
 *   並在 AT32F405 上真實執行，且具備無條件自動回退保護（Auto-Fallback）。
 *
 * 行為（100% 不觸碰 0x08028000 以上任何板載配置與出廠校準區）：
 *   1. 設定 SCB->VTOR = 0x08005200。
 *   2. 使用 Cortex-M4 SysTick 精準延遲約 3 秒（便於主機端觀測 3151:502A 離線後再自動重現）。
 *   3. 解鎖 AT32F405 EFC，僅擦除並寫入 Boot Mailbox (0x08004800 = 0x55AA55AA)，再上鎖。
 *   4. 觸發 NVIC_SystemReset()，自動退回原廠 3151:502A Bootloader。
 *   5. 所有例外向量（NMI / HardFault / BusFault 等）亦直接導向立即回退函式，防止任何異常鎖死。
 */

#include <stdint.h>

#define CFW_APP_ORIGIN 0x08005200UL
#define CFW_BOOT_MAILBOX_ADDR 0x08004800UL
#define CFW_BOOT_MAILBOX_MAGIC 0x55AA55AAUL

/* Cortex-M4 SCB 與 SysTick 暫存器 */
#define SCB_VTOR (*(volatile uint32_t *)0xE000ED08UL)
#define SCB_AIRCR (*(volatile uint32_t *)0xE000ED0CUL)
#define SCB_AIRCR_VECTKEY 0x05FA0000UL
#define SCB_AIRCR_SYSRESETREQ (1UL << 2)
#define SCB_AIRCR_PRIGROUP_MASK 0x00000700UL

#define SYST_CSR (*(volatile uint32_t *)0xE000E010UL)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014UL)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018UL)
#define SYST_CSR_ENABLE (1UL << 0)
#define SYST_CSR_CLKSOURCE (1UL << 2)
#define SYST_CSR_COUNTFLAG (1UL << 16)

/* AT32F405 CRM 時脈狀態暫存器（用於判斷開機當下 SYSCLK 來源） */
#define CRM_CFG (*(volatile uint32_t *)0x40023808UL)
#define CRM_CFG_SCLKSTS_MASK 0x0000000CUL
#define CRM_CFG_SCLKSTS_PLL 0x00000008UL

/* AT32F405 內嵌 Flash 控制器（EFC，與實機 2304_v309 反組譯序列完全一致） */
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

extern uint32_t _estack;

void Reset_Handler(void);
void Fallback_Handler(void);

static void efc_wait_idle(void) {
    uint32_t timeout = 0x00200000UL;
    while (((EFC_STS & EFC_STS_OBF) != 0UL) && (timeout > 0UL)) {
        timeout--;
    }
}

static void efc_write_boot_mailbox_and_reset(void) {
    __asm__ volatile("cpsid i" ::: "memory");

    /* 解鎖 EFC */
    EFC_UNLOCK = EFC_UNLOCK_KEY1;
    EFC_UNLOCK = EFC_UNLOCK_KEY2;
    efc_wait_idle();

    /* 僅擦除並寫入 0x08004800（Boot Mailbox），最多重試 8 次以確保可靠落盤 */
    for (uint32_t attempt = 0UL; attempt < 8UL; ++attempt) {
        if (*(volatile uint32_t *)CFW_BOOT_MAILBOX_ADDR == CFW_BOOT_MAILBOX_MAGIC) {
            break;
        }

        /* 單頁擦除 0x08004800（2 KB 頁） */
        EFC_CTRL |= EFC_CTRL_SECERS;
        EFC_ADDR = CFW_BOOT_MAILBOX_ADDR;
        EFC_CTRL |= EFC_CTRL_ERSTR;
        efc_wait_idle();
        EFC_CTRL &= ~EFC_CTRL_SECERS;

        /* 寫入 32-bit 魔術字 0x55AA55AA */
        EFC_CTRL |= EFC_CTRL_FPRGM;
        *(volatile uint32_t *)CFW_BOOT_MAILBOX_ADDR = CFW_BOOT_MAILBOX_MAGIC;
        efc_wait_idle();
        EFC_CTRL &= ~EFC_CTRL_FPRGM;
    }

    /* 重新上鎖 EFC */
    EFC_CTRL |= EFC_CTRL_OPLK;

    /* 系統軟體復位，交回原廠 3151:502A Bootloader */
    __asm__ volatile("dsb sy" ::: "memory");
    SCB_AIRCR = (SCB_AIRCR & SCB_AIRCR_PRIGROUP_MASK) | SCB_AIRCR_VECTKEY | SCB_AIRCR_SYSRESETREQ;
    __asm__ volatile("dsb sy" ::: "memory");

    for (;;) {
        __asm__ volatile("nop");
    }
}

static void delay_approx_3s(void) {
    /*
     * 依 CRM->CFG 判斷目前系統時脈：
     *   - 若 Bootloader 保留 PLL（216 MHz），每 50 ms 約 10,800,000 cycles
     *   - 若復位為預設內部振盪器（8 MHz HICK），每 50 ms 約 400,000 cycles
     * 兩種情況皆低於 SysTick 24-bit 上限（16,777,215），跑 60 次約 3.0 秒。
     */
    uint32_t ticks_50ms =
        ((CRM_CFG & CRM_CFG_SCLKSTS_MASK) == CRM_CFG_SCLKSTS_PLL) ? 10800000UL : 400000UL;

    SYST_CSR = 0UL;
    SYST_RVR = ticks_50ms - 1UL;
    SYST_CVR = 0UL;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;

    for (uint32_t slice = 0UL; slice < 60UL; ++slice) {
        while ((SYST_CSR & SYST_CSR_COUNTFLAG) == 0UL) {
            __asm__ volatile("nop");
        }
    }

    SYST_CSR = 0UL;
}

void Reset_Handler(void) {
    SCB_VTOR = CFW_APP_ORIGIN;
    __asm__ volatile("dsb sy\n\tisb sy" ::: "memory");

    /* 維持離線狀態約 3 秒，供主機端客觀觀測自定義韌體實際接管晶片 */
    delay_approx_3s();

    /* 自動寫回 Boot Mailbox 並重啟回原廠 3151:502A Bootloader */
    efc_write_boot_mailbox_and_reset();
}

void Fallback_Handler(void) {
    efc_write_boot_mailbox_and_reset();
}

/* Cortex-M4 基本 16 筆例外向量表，所有異常皆無條件導向安全回退 */
__attribute__((section(".isr_vector"), used)) const uint32_t g_isr_vector[16] = {
    (uint32_t)&_estack,
    (uint32_t)Reset_Handler,    /* Reset */
    (uint32_t)Fallback_Handler, /* NMI */
    (uint32_t)Fallback_Handler, /* HardFault */
    (uint32_t)Fallback_Handler, /* MemManage */
    (uint32_t)Fallback_Handler, /* BusFault */
    (uint32_t)Fallback_Handler, /* UsageFault */
    0UL,
    0UL,
    0UL,
    0UL,
    (uint32_t)Fallback_Handler, /* SVCall */
    (uint32_t)Fallback_Handler, /* DebugMonitor */
    0UL,
    (uint32_t)Fallback_Handler, /* PendSV */
    (uint32_t)Fallback_Handler, /* SysTick */
};
