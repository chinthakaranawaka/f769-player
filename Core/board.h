/* Board memory map and shared handles.
 *
 * External SDRAM, 16 MB at 0xC0000000:
 *   0xC0000000  1 MB   LCD frame buffer (800x480 RGB565 = 768 kB)
 *   0xC0100000  3 MB   LVGL heap (LV_MEM_ADR in lv_conf.h)
 *   0xC0400000 12 MB   sdram_alloc(): stream FIFO, album art, track list, echo/reverb delay lines
 *
 * Internal RAM: DTCM (128 kB, never cached) holds the main stack and every DMA buffer (section .dtcm);
 * SRAM1/2 hold .data/.bss, the FreeRTOS heap and the C heap.
 */
#ifndef BOARD_H
#define BOARD_H
#include <stdint.h>
#define SDRAM_BASE        0xC0000000u
#define SDRAM_SIZE        0x01000000u
#define FRAMEBUFFER_ADDR  0xC0000000u
#define LVGL_HEAP_ADDR    0xC0100000u
#define SDRAM_POOL_ADDR   0xC0400000u
#define SDRAM_POOL_END    (SDRAM_BASE + SDRAM_SIZE)
#define LCD_W 800
#define LCD_H 480
void lv_port_init(void);
#endif
