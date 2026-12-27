/*
 * MonsGeek FUN60 Pro（Artery AT32F405 / RY5088）App Slot 連結腳本
 *
 * 記憶體配置說明（保留原廠 Bootloader，避免刷磚並確保可隨時以 DFU 救回）：
 *   0x08000000 - 0x08004FFF (20 KB)   : 原廠 RY Bootloader（嚴禁覆寫）
 *   0x08005000 - 0x080051FF (512 B)   : Chip-ID 標頭（"AT32F405 8KMKB"）
 *   0x08005200 - 0x080257FF (~129 KB) : 本自定義韌體 App Slot（本腳本連結目標）
 *   0x08025800 - 0x08027FFF (10 KB)   : 原廠預留 Patch 區
 *   0x08028000 - 0x08037FFF (64 KB)   : 設定檔、鍵位、巨集與磁軸出廠校準資料區
 *
 * 執行期必須於 SystemInit() 中將 SCB->VTOR 設為 0x08005200（VECT_TAB_OFFSET = 0x5200）。
 */

ENTRY(Reset_Handler)

_estack         = 0x20018000; /* 96 KB 預設 SRAM 頂端（0x20000000 + 0x18000，相容所有未改 EOPB0 之 AT32F405） */
_Min_Heap_Size  = 0x400;      /* 最小堆積保留 1 KB */
_Min_Stack_Size = 0x800;      /* 最小堆疊保留 2 KB */

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08005200, LENGTH = 0x20600
    RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 96K
}

SECTIONS
{
    /* 中斷向量表固定置於 App Slot 起始位址 0x08005200 */
    .isr_vector :
    {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } >FLASH

    /* 程式碼區段 */
    .text :
    {
        . = ALIGN(4);
        *(.text)
        *(.text*)
        *(.glue_7)
        *(.glue_7t)
        *(.eh_frame)
        KEEP(*(.init))
        KEEP(*(.fini))
        . = ALIGN(4);
        _etext = .;
    } >FLASH

    /* 唯讀常數區段 */
    .rodata :
    {
        . = ALIGN(4);
        *(.rodata)
        *(.rodata*)
        . = ALIGN(4);
    } >FLASH

    .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } >FLASH
    .ARM :
    {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } >FLASH

    .preinit_array :
    {
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array*))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } >FLASH

    .init_array :
    {
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array*))
        PROVIDE_HIDDEN(__init_array_end = .);
    } >FLASH

    .fini_array :
    {
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT(.fini_array.*)))
        KEEP(*(.fini_array*))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } >FLASH

    /* 已初始化資料區段（載入於 FLASH，開機複製至 RAM） */
    _sidata = LOADADDR(.data);
    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data)
        *(.data*)
        *(.RamFunc)
        *(.RamFunc*)
        . = ALIGN(4);
        _edata = .;
    } >RAM AT> FLASH

    /* 未初始化資料區段（開機清零，不佔用 FLASH 映像空間） */
    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        __bss_start__ = _sbss;
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
        __bss_end__ = _ebss;
    } >RAM

    /* 確保 RAM 足夠容納最小 Heap 與 Stack（不佔用 FLASH 映像空間） */
    ._user_heap_stack (NOLOAD) :
    {
        . = ALIGN(8);
        PROVIDE(end = .);
        PROVIDE(_end = .);
        . = . + _Min_Heap_Size;
        . = . + _Min_Stack_Size;
        . = ALIGN(8);
    } >RAM

    .ARM.attributes 0 : { *(.ARM.attributes) }
}
