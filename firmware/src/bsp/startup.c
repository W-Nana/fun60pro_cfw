/*
 * Artery AT32F405 App Slot（0x08005200）完整 Cortex-M4F 啟動程式碼與中斷向量表
 *
 * 安全設計：
 *   - 開機即設定 SCB->VTOR = 0x08005200 並啟用 FPU（CP10/CP11）
 *   - 完整初始化 .data 與 .bss 後呼叫 main()
 *   - 所有硬體錯誤向量（NMI / HardFault / MemManage / BusFault / UsageFault）皆無條件
 *     導向 bsp_enter_ry_bootloader()，自動寫回 Boot Mailbox 退回原廠 3151:502A，永不鎖死。
 */

#include "bsp.h"
#include "cfw/board_config.h"

#include <stdint.h>

#define SCB_VTOR_REG (*(volatile uint32_t *)0xE000ED08UL)
#define SCB_CPACR_REG (*(volatile uint32_t *)0xE000ED88UL)

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

extern int main(void);
extern void SysTick_Handler(void);
extern void DMA1_Channel1_IRQHandler(void);
extern void OTGHS_IRQHandler(void);

void Reset_Handler(void);
void Fault_Fallback_Handler(void);
void Default_IRQHandler(void);

void Reset_Handler(void) {
    /* 1. 指向 App Slot 向量表並啟用 Cortex-M4F 硬體浮點單元 */
    SCB_VTOR_REG = CFW_MEM_APP_ORIGIN;
    SCB_CPACR_REG |= (0xFUL << 20);
    __asm__ volatile("dsb sy\n\tisb sy" ::: "memory");

    /* 2. 複製已初始化 .data 區段至 SRAM */
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }

    /* 3. 清零未初始化 .bss 區段 */
    dst = &_sbss;
    while (dst < &_ebss) {
        *dst++ = 0UL;
    }

    /* 4. 開啟全局中斷並進入主韌體 */
    __asm__ volatile("cpsie i" ::: "memory");
    (void)main();

    /* 若 main 意外返回，無條件退回原廠 Bootloader */
    bsp_enter_ry_bootloader();
}

void Fault_Fallback_Handler(void) {
    bsp_enter_ry_bootloader();
}

void Default_IRQHandler(void) {
    /* 保留未啟用中斷空函式，避免意外進入死迴圈 */
}

#define DEF_IRQ ((uint32_t)Default_IRQHandler)

/*
 * AT32F405 完整中斷向量表（16 系統異常 + 82 週邊 IRQ = 98 筆，純標準 C11 無 GNU 擴充）
 *   - IRQ 11 (index 27): DMA1_Channel1_IRQHandler (WS2812 SPI2_TX DMA)
 *   - IRQ 77 (index 93): OTGHS_IRQHandler         (USB 2.0 High-Speed)
 */
__attribute__((section(".isr_vector"), used)) const uint32_t g_isr_vector[98] = {
    (uint32_t)&_estack,
    (uint32_t)Reset_Handler,
    (uint32_t)Fault_Fallback_Handler, /* NMI */
    (uint32_t)Fault_Fallback_Handler, /* HardFault */
    (uint32_t)Fault_Fallback_Handler, /* MemManage */
    (uint32_t)Fault_Fallback_Handler, /* BusFault */
    (uint32_t)Fault_Fallback_Handler, /* UsageFault */
    0UL,
    0UL,
    0UL,
    0UL,
    DEF_IRQ, /* SVCall */
    DEF_IRQ, /* DebugMonitor */
    0UL,
    DEF_IRQ,                   /* PendSV */
    (uint32_t)SysTick_Handler, /* SysTick (1 kHz) */
    /* IRQ 0..9 */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 10..19（IRQ 11 = DMA1_Channel1） */
    DEF_IRQ,
    (uint32_t)DMA1_Channel1_IRQHandler,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 20..29 */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 30..39 */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 40..49 */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 50..59 */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 60..69 */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 70..79（IRQ 77 = OTGHS） */
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    DEF_IRQ,
    (uint32_t)OTGHS_IRQHandler,
    DEF_IRQ,
    DEF_IRQ,
    /* IRQ 80..81 */
    DEF_IRQ,
    DEF_IRQ,
};
