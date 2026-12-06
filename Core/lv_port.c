/* LVGL display + touch drivers for the 4" 800x480 DSI panel and FT6x06 touch controller. */
#include "board.h"
#include "lvgl.h"
#include "stm32f769i_discovery_lcd.h"
#include "stm32f769i_discovery_ts.h"
#include "stm32f769i_discovery.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <string.h>
#include "app.h"

extern LTDC_HandleTypeDef hltdc_discovery;
extern SemaphoreHandle_t  g_i2c_mutex;

#define DRAW_LINES 48
static uint8_t draw_buf[LCD_W * DRAW_LINES * 2] __attribute__((aligned(32)));

static void flush_cb(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
    uint16_t *fb = (uint16_t *)FRAMEBUFFER_ADDR;
    int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++, px += w * 2)
        memcpy(fb + y * LCD_W + a->x1, px, (size_t)w * 2);
    /* the LTDC reads the SDRAM directly: push the touched rows out of the D-cache */
    SCB_CleanDCache_by_Addr((uint32_t *)(fb + a->y1 * LCD_W), (a->y2 - a->y1 + 1) * LCD_W * 2);
    lv_display_flush_ready(disp);
}

static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    static TS_StateTypeDef ts;
    static int16_t lx, ly;
    (void)indev;
    int rtos = xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
    if (rtos) xSemaphoreTake(g_i2c_mutex, portMAX_DELAY);       /* touch and codec share I2C4 */
    BSP_TS_GetState(&ts);
    if (rtos) xSemaphoreGive(g_i2c_mutex);
    if (ts.touchDetected && ts.touchX[0] < LCD_W && ts.touchY[0] < LCD_H) {
        lx = (int16_t)ts.touchX[0]; ly = (int16_t)ts.touchY[0];
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
    data->point.x = lx; data->point.y = ly;
}

void lv_port_init(void)
{
    LTDC_LayerCfgTypeDef cfg = { 0 };

    BSP_LCD_Init();                                   /* DSI + LTDC + panel, also starts the SDRAM */
    memset((void *)FRAMEBUFFER_ADDR, 0, LCD_W * LCD_H * 2);
    SCB_CleanDCache_by_Addr((uint32_t *)FRAMEBUFFER_ADDR, LCD_W * LCD_H * 2);
    /* one RGB565 layer instead of the BSP's ARGB8888 default: half the memory traffic */
    cfg.WindowX0 = 0; cfg.WindowX1 = LCD_W; cfg.WindowY0 = 0; cfg.WindowY1 = LCD_H;
    cfg.PixelFormat = LTDC_PIXEL_FORMAT_RGB565;
    cfg.FBStartAdress = FRAMEBUFFER_ADDR;
    cfg.Alpha = 255; cfg.Alpha0 = 0;
    cfg.BlendingFactor1 = LTDC_BLENDING_FACTOR1_PAxCA;
    cfg.BlendingFactor2 = LTDC_BLENDING_FACTOR2_PAxCA;
    cfg.ImageWidth = LCD_W; cfg.ImageHeight = LCD_H;
    HAL_LTDC_ConfigLayer(&hltdc_discovery, &cfg, 0);
    BSP_LCD_DisplayOn();
    BSP_TS_Init(LCD_W, LCD_H);

    lv_init();
    lv_tick_set_cb(HAL_GetTick);
    lv_display_t *disp = lv_display_create(LCD_W, LCD_H);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, draw_buf, NULL, sizeof draw_buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_cb);
}

void gui_task(void *arg)
{
    (void)arg;
    uint32_t blink = 0;
    for (;;) {
        if (HAL_GetTick() - blink >= 500) { blink = HAL_GetTick(); BSP_LED_Toggle(LED2); }   /* alive indicator */
        uint32_t d = lv_timer_handler();
        if (d > 10) d = 10;
        if (d < 1) d = 1;
        vTaskDelay(pdMS_TO_TICKS(d));
    }
}
