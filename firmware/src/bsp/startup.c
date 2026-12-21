/*
 * Artery AT32F405 App Slot 啟動程式碼骨架
 *
 * TODO（硬體 Bring-up 階段實作）：
 *   1. 設定 SCB->VTOR = CFW_MEM_APP_ORIGIN（0x08005200）
 *   2. 複製 .data 至 SRAM 並清零 .bss
 *   3. 整合 Artery AT32F402_405 BSP 的完整中斷向量表與時脈初始化（12 MHz HEXT -> 216 MHz）
 *   4. 呼叫 main()
 */

#include <stdint.h>

extern uint32_t _estack;
extern int main(void);

void Reset_Handler(void);
void Default_Handler(void);

__attribute__((section(".isr_vector"), used)) const uint32_t g_isr_vector[] = {
    (uint32_t)&_estack,
    (uint32_t)Reset_Handler,
    (uint32_t)Default_Handler, /* NMI */
    (uint32_t)Default_Handler, /* HardFault */
};

void Reset_Handler(void) {
    (void)main();
    for (;;) {
        __asm__ volatile("wfi");
    }
}

void Default_Handler(void) {
    for (;;) {
        __asm__ volatile("bkpt #0");
    }
}
