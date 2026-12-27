/*
 * Artery AT32F405 WS2812 RGB 驅動（SPI2 + DMA1 CH1，PA10 AF5）
 */

#include "at32f402_405.h"
#include "bsp.h"

#include <string.h>

#define BSP_WS2812_RESET_TAIL_BYTES 4U
#define BSP_WS2812_DMA_BYTES (CFW_WS2812_FRAME_BYTES + BSP_WS2812_RESET_TAIL_BYTES)

static uint8_t g_dma_tx_buf[BSP_WS2812_DMA_BYTES];
static volatile bool g_dma_busy = false;

void DMA1_Channel1_IRQHandler(void) {
    if (dma_interrupt_flag_get(DMA1_FDT1_FLAG) != RESET) {
        dma_flag_clear(DMA1_FDT1_FLAG);
        dma_channel_enable(DMA1_CHANNEL1, FALSE);
        g_dma_busy = false;
    }
}

void bsp_rgb_init(void) {
    gpio_init_type gi;
    spi_init_type spi_cfg;
    dma_init_type dma_cfg;

    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_SPI2_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_DMA1_PERIPH_CLOCK, TRUE);

    /* PB13 拉高開啟 WS2812 RGB 5V 電源開關 MOSFET（對齊 2304_v309 0x12c32 / 0x14856） */
    gpio_default_para_init(&gi);
    gi.gpio_pins = GPIO_PINS_13;
    gi.gpio_mode = GPIO_MODE_OUTPUT;
    gi.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gi.gpio_pull = GPIO_PULL_NONE;
    gi.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gi);
    GPIOB->scr = GPIO_PINS_13;

    /* PA10 -> SPI2 MOSI (AF5) */
    gpio_default_para_init(&gi);
    gi.gpio_pins = GPIO_PINS_10;
    gi.gpio_mode = GPIO_MODE_MUX;
    gi.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gi.gpio_pull = GPIO_PULL_UP;
    gi.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOA, &gi);
    gpio_pin_mux_config(GPIOA, GPIO_PINS_SOURCE10, GPIO_MUX_5);

    /* SPI2: 108 MHz APB1 / 16 = 6.75 MHz（148 ns/bit） */
    spi_default_para_init(&spi_cfg);
    spi_cfg.transmission_mode = SPI_TRANSMIT_HALF_DUPLEX_TX;
    spi_cfg.master_slave_mode = SPI_MODE_MASTER;
    spi_cfg.mclk_freq_division = SPI_MCLK_DIV_16;
    spi_cfg.first_bit_transmission = SPI_FIRST_BIT_MSB;
    spi_cfg.frame_bit_num = SPI_FRAME_8BIT;
    spi_cfg.clock_polarity = SPI_CLOCK_POLARITY_LOW;
    spi_cfg.clock_phase = SPI_CLOCK_PHASE_2EDGE;
    spi_cfg.cs_mode_selection = SPI_CS_SOFTWARE_MODE;
    spi_init(SPI2, &spi_cfg);
    spi_half_duplex_direction_set(SPI2, SPI_HALF_DUPLEX_DIRECTION_TX);
    spi_hardware_cs_output_enable(SPI2, TRUE);
    spi_i2s_dma_transmitter_enable(SPI2, TRUE);
    spi_enable(SPI2, TRUE);

    memset(g_dma_tx_buf, CFW_WS2812_BIT0, CFW_WS2812_FRAME_BYTES);
    memset(&g_dma_tx_buf[CFW_WS2812_FRAME_BYTES], 0x00U, BSP_WS2812_RESET_TAIL_BYTES);

    /* DMA1 CH1 + DMAMUX -> SPI2_TX */
    dma_reset(DMA1_CHANNEL1);
    dma_default_para_init(&dma_cfg);
    dma_cfg.buffer_size = BSP_WS2812_DMA_BYTES;
    dma_cfg.direction = DMA_DIR_MEMORY_TO_PERIPHERAL;
    dma_cfg.memory_base_addr = (uint32_t)g_dma_tx_buf;
    dma_cfg.memory_data_width = DMA_MEMORY_DATA_WIDTH_BYTE;
    dma_cfg.memory_inc_enable = TRUE;
    dma_cfg.peripheral_base_addr = (uint32_t)&SPI2->dt;
    dma_cfg.peripheral_data_width = DMA_PERIPHERAL_DATA_WIDTH_BYTE;
    dma_cfg.peripheral_inc_enable = FALSE;
    dma_cfg.priority = DMA_PRIORITY_MEDIUM;
    dma_cfg.loop_mode_enable = FALSE;
    dma_init(DMA1_CHANNEL1, &dma_cfg);

    dmamux_enable(DMA1, TRUE);
    dmamux_init(DMA1MUX_CHANNEL1, DMAMUX_DMAREQ_ID_SPI2_TX);
    dma_interrupt_enable(DMA1_CHANNEL1, DMA_FDT_INT, TRUE);
    nvic_irq_enable(DMA1_Channel1_IRQn, 2U, 0U);
}

bool bsp_rgb_is_busy(void) {
    return g_dma_busy;
}

void bsp_rgb_send_frame(const uint8_t spi_buf[CFW_WS2812_FRAME_BYTES]) {
    if (spi_buf == NULL || g_dma_busy) {
        return;
    }
    memcpy(g_dma_tx_buf, spi_buf, CFW_WS2812_FRAME_BYTES);
    memset(&g_dma_tx_buf[CFW_WS2812_FRAME_BYTES], 0x00U, BSP_WS2812_RESET_TAIL_BYTES);
    g_dma_busy = true;
    dma_channel_enable(DMA1_CHANNEL1, FALSE);
    dma_flag_clear(DMA1_FDT1_FLAG);
    dma_data_number_set(DMA1_CHANNEL1, BSP_WS2812_DMA_BYTES);
    dma_channel_enable(DMA1_CHANNEL1, TRUE);
}
