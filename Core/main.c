/* F769 MP3 player + internet radio: board start-up and task creation. */
#include "board.h"
#include "app.h"
#include "ui.h"
#include "lvgl.h"
#include "stm32f7xx_hal.h"
#include "stm32f769i_discovery.h"
#include "ff_gen_drv.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const Diskio_drvTypeDef SD_Driver;

app_state_t       g_app;
SemaphoreHandle_t g_i2c_mutex;
static FATFS      fs;
static char       sd_path[4];
static UART_HandleTypeDef hlog;
static uint32_t   sdram_next = SDRAM_POOL_ADDR;

/* ---------------------------------------------------------------- small services */
void *sdram_alloc(size_t bytes)
{
    uint32_t p = sdram_next;
    bytes = (bytes + 31u) & ~31u;
    if (p + bytes > SDRAM_POOL_END) { app_log("sdram_alloc: out of memory\r\n"); for (;;) { } }
    sdram_next += (uint32_t)bytes;
    memset((void *)p, 0, bytes);
    return (void *)p;
}

void app_lock(void)   { if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) taskENTER_CRITICAL(); }
void app_unlock(void) { if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) taskEXIT_CRITICAL(); }

void app_str_set(char *dst, size_t dstsz, const char *src)
{
    char tmp[STR_MAX];
    size_t n = dstsz < sizeof tmp ? dstsz : sizeof tmp;
    utf8_clean(tmp, n, src);                           /* valid UTF-8, never a half character */
    app_lock(); memcpy(dst, tmp, n); dst[n - 1] = 0; app_unlock();
}
void app_str_get(char *dst, size_t dstsz, const char *src)
{
    app_lock(); snprintf(dst, dstsz, "%s", src); app_unlock();
}

/* debug log on the ST-LINK virtual COM port (USART1, PA9/PA10, 115200 8N1) */
static void log_init(void)
{
    GPIO_InitTypeDef g = { 0 };
    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    g.Pin = GPIO_PIN_9 | GPIO_PIN_10; g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH; g.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOA, &g);
    hlog.Instance = USART1;
    hlog.Init.BaudRate = 115200; hlog.Init.WordLength = UART_WORDLENGTH_8B; hlog.Init.StopBits = UART_STOPBITS_1;
    hlog.Init.Parity = UART_PARITY_NONE; hlog.Init.Mode = UART_MODE_TX; hlog.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&hlog);
}
/* polled output straight to USART1: works inside fault handlers with interrupts off */
static void log_raw(const char *s)
{
    if (!hlog.Instance) return;
    for (; *s; s++) {
        while (!(USART1->ISR & USART_ISR_TXE)) { }
        USART1->TDR = (uint8_t)*s;
    }
    while (!(USART1->ISR & USART_ISR_TC)) { }
}

static const char *cur_task(void)
{
    return xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED ? "(boot)" : pcTaskGetName(NULL);
}

void app_fatal(const char *what, const char *file, int line)
{
    char b[200];
    __disable_irq();
    const char *f = strrchr(file, '/');
    snprintf(b, sizeof b, "\r\n*** %s at %s:%d (task %s)\r\n", what, f ? f + 1 : file, line, cur_task());
    log_raw(b);
    BSP_LED_On(LED1);
    for (;;) { }
}

/* called from the fault handlers with the stacked exception frame */

void fault_report(const uint32_t *frame, uint32_t exc_return)
{
    char b[260];
    __disable_irq();
    snprintf(b, sizeof b,
        "\r\n*** CPU FAULT (task %s)\r\n"
        "PC=%08lx LR=%08lx R0=%08lx R1=%08lx R2=%08lx R3=%08lx\r\n"
        "CFSR=%08lx HFSR=%08lx MMFAR=%08lx BFAR=%08lx EXC_RETURN=%08lx\r\n",
        cur_task(), frame[6], frame[5], frame[0], frame[1], frame[2], frame[3],
        SCB->CFSR, SCB->HFSR, SCB->MMFAR, SCB->BFAR, exc_return);
    log_raw(b);
    /* raw stack above the frame: code addresses (0x080xxxxx) in here show the call chain */
    const uint32_t *sp = frame + ((exc_return & 0x10) ? 8 : 26);
    log_raw("stack:");
    for (int i = 0; i < 32; i++) {
        snprintf(b, sizeof b, "%s%08lx", (i % 8) ? " " : "\r\n  ", (unsigned long)sp[i]);
        log_raw(b);
    }
    log_raw("\r\n");
    BSP_LED_On(LED1);
    for (;;) { }
}

static SemaphoreHandle_t log_mutex;

void app_log(const char *fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    if (n <= 0 || !hlog.Instance) return;
    /* one task at a time, otherwise the HAL drops the second message (HAL_BUSY) */
    int locked = log_mutex && __get_IPSR() == 0 && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
    if (locked) xSemaphoreTake(log_mutex, portMAX_DELAY);
    HAL_UART_Transmit(&hlog, (uint8_t *)b, (uint16_t)n, 200);
    if (locked) xSemaphoreGive(log_mutex);
}

/* ---------------------------------------------------------------- CPU set-up */
static void mpu_config(void)
{
    /* Same layout as ST's STM32F769I-Discovery examples. */
    MPU_Region_InitTypeDef r = { 0 };
    HAL_MPU_Disable();

    /* 0: no access to the unused external-memory area 0x60000000-0xDFFFFFFF (sub-regions 3..6).
       Stops the Cortex-M7 from making speculative reads into empty FMC/QSPI banks. */
    r.Enable = MPU_REGION_ENABLE;
    r.Number = MPU_REGION_NUMBER0;
    r.BaseAddress = 0x00000000;
    r.Size = MPU_REGION_SIZE_4GB;
    r.AccessPermission = MPU_REGION_NO_ACCESS;
    r.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
    r.IsCacheable = MPU_ACCESS_NOT_CACHEABLE;
    r.IsShareable = MPU_ACCESS_SHAREABLE;
    r.TypeExtField = MPU_TEX_LEVEL0;
    r.SubRegionDisable = 0x87;
    r.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
    HAL_MPU_ConfigRegion(&r);

    /* 1: SDRAM, cacheable write-through (CPU writes always reach the SDRAM) */
    r.Number = MPU_REGION_NUMBER1;
    r.BaseAddress = SDRAM_BASE;
    r.Size = MPU_REGION_SIZE_16MB;
    r.AccessPermission = MPU_REGION_FULL_ACCESS;
    r.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;
    r.IsCacheable = MPU_ACCESS_CACHEABLE;
    r.IsShareable = MPU_ACCESS_NOT_SHAREABLE;
    r.SubRegionDisable = 0x00;
    r.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
    HAL_MPU_ConfigRegion(&r);

    /* 2: FMC control registers */
    r.Number = MPU_REGION_NUMBER2;
    r.BaseAddress = 0xA0000000;
    r.Size = MPU_REGION_SIZE_8KB;
    r.AccessPermission = MPU_REGION_FULL_ACCESS;
    r.IsBufferable = MPU_ACCESS_BUFFERABLE;
    r.IsCacheable = MPU_ACCESS_NOT_CACHEABLE;
    r.IsShareable = MPU_ACCESS_SHAREABLE;
    HAL_MPU_ConfigRegion(&r);

    HAL_MPU_Enable(MPU_PRIVILEGED_DEFAULT);
}

/* HSE 25 MHz -> PLL -> 216 MHz SYSCLK, 48 MHz for SDMMC (PLLQ = 9) */
static void clock_config(void)
{
    RCC_OscInitTypeDef osc = { 0 };
    RCC_ClkInitTypeDef clk = { 0 };
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 25; osc.PLL.PLLN = 432; osc.PLL.PLLP = RCC_PLLP_DIV2; osc.PLL.PLLQ = 9; osc.PLL.PLLR = 7;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) for (;;) { }
    if (HAL_PWREx_EnableOverDrive() != HAL_OK) for (;;) { }
    clk.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4;
    clk.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_7) != HAL_OK) for (;;) { }
}

/* ---------------------------------------------------------------- FreeRTOS hooks */
void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    (void)t;
    (void)name;
    app_fatal("stack overflow", "task stack", 0);
}
void vApplicationMallocFailedHook(void)
{
    app_fatal("FreeRTOS heap exhausted", "heap_4.c", 0);
}

/* All hardware start-up runs here, inside a task. FreeRTOS calls made before vTaskStartScheduler()
 * leave interrupts masked (BASEPRI) until the scheduler starts, which stops the HAL tick and makes
 * every HAL_Delay() in the BSP drivers hang. This task then carries on as the GUI task. */
static void startup_task(void *arg)
{
    (void)arg;
    app_log("lcd: init\r\n");
    lv_port_init();
    ui_splash("Reading SD card...");
    lv_timer_handler();
    app_log("lcd: ok (SDRAM 72 MHz)\r\n");

    cfg_defaults();
    if (FATFS_LinkDriver(&SD_Driver, sd_path) == 0 && f_mount(&fs, "0:/", 1) == FR_OK) {
        g_app.sd_ok = 1;
        cfg_load();
        int n = lib_scan();
        app_log("sd: %d tracks, %d stations\r\n", n, g_cfg.n_stations);
    } else {
        app_log("sd: no card or mount failed\r\n");
    }
    srand(HAL_GetTick() ^ 0x5bd1e995u);

    player_init();
    ui_create();
    app_log("ui: ready\r\n");
    /* priorities: audio > network > GUI */
    xTaskCreate(player_task, "player", 4096, NULL, 4, NULL);
    xTaskCreate(radio_task,  "radio",  2048, NULL, 3, NULL);
    gui_task(NULL);                                    /* never returns */
}

int main(void)
{
    mpu_config();
    SCB_EnableICache();
    SCB_EnableDCache();
    HAL_Init();
    clock_config();
    /* I/O compensation cell: recommended for GPIOs switching above 50 MHz (SDRAM bus runs at 108 MHz) */
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    HAL_EnableCompensationCell();
    log_init();
    app_log("\r\nF769 player starting\r\n");
    BSP_LED_Init(LED1);
    BSP_LED_Init(LED2);

    /* nothing between here and vTaskStartScheduler() may depend on interrupts */
    g_i2c_mutex = xSemaphoreCreateMutex();
    log_mutex = xSemaphoreCreateMutex();
    /* report MemManage / BusFault / UsageFault separately instead of escalating to HardFault */
    SCB->SHCSR |= SCB_SHCSR_MEMFAULTENA_Msk | SCB_SHCSR_BUSFAULTENA_Msk | SCB_SHCSR_USGFAULTENA_Msk;
    xTaskCreate(startup_task, "gui", 4096, NULL, 2, NULL);
    vTaskStartScheduler();
    for (;;) { }
}
