/* FatFs disk driver for the on-board microSD slot (SDMMC2, DMA).
 *  - every transfer goes through a bounce buffer in DTCM (never cached): no cache maintenance needed
 *  - the calling task sleeps on a semaphore during DMA, so lower-priority tasks (GUI) keep running
 *  - transfer errors and timeouts are detected and retried; ST's BSP does not report errors itself */
#include "ff_gen_drv.h"
#include "stm32f769i_discovery_sd.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include <string.h>

#define CHUNK_SECTORS 16
#define XFER_TIMEOUT_MS 500
#define READY_TIMEOUT_MS 500
#define RETRIES 3

extern SD_HandleTypeDef uSdHandle;
volatile uint32_t g_sd_errors, g_sd_retries;

static uint8_t bounce[CHUNK_SECTORS * 512] __attribute__((section(".dtcm"), aligned(32)));
static SemaphoreHandle_t done_sem;
static volatile int8_t xfer_status;           /* 0 pending, 1 ok, -1 error */
static volatile DSTATUS stat = STA_NOINIT;

static void xfer_end(int8_t st)
{
    BaseType_t woken = pdFALSE;
    xfer_status = st;
    if (done_sem) xSemaphoreGiveFromISR(done_sem, &woken);
    portYIELD_FROM_ISR(woken);
}
void BSP_SD_ReadCpltCallback(void)  { xfer_end(1); }
void BSP_SD_WriteCpltCallback(void) { xfer_end(1); }
void BSP_SD_AbortCallback(void)     { xfer_end(-1); }
void HAL_SD_ErrorCallback(SD_HandleTypeDef *hsd) { (void)hsd; xfer_end(-1); }

static int wait_ready(void)
{
    uint32_t t0 = HAL_GetTick();
    while (BSP_SD_GetCardState() != SD_TRANSFER_OK) {
        if (HAL_GetTick() - t0 > READY_TIMEOUT_MS) return -1;
        vTaskDelay(1);
    }
    return 0;
}

/* one DMA transfer of n sectors to/from the bounce buffer; 0 = ok */
static int xfer(int write, DWORD sector, UINT n)
{
    for (int attempt = 0; attempt < RETRIES; attempt++) {
        if (attempt) {
            g_sd_retries++;
            HAL_SD_Abort(&uSdHandle);
            vTaskDelay(2);
        }
        if (wait_ready() != 0) continue;
        xSemaphoreTake(done_sem, 0);                 /* clear a stale completion */
        xfer_status = 0;
        uint8_t r = write ? BSP_SD_WriteBlocks_DMA((uint32_t *)bounce, sector, n)
                          : BSP_SD_ReadBlocks_DMA((uint32_t *)bounce, sector, n);
        if (r != MSD_OK) continue;
        if (xSemaphoreTake(done_sem, pdMS_TO_TICKS(XFER_TIMEOUT_MS)) != pdTRUE || xfer_status != 1) continue;
        if (write && wait_ready() != 0) continue;    /* card programming */
        return 0;
    }
    g_sd_errors++;
    return -1;
}

static DSTATUS sd_status(BYTE lun) { (void)lun; return stat; }

static DSTATUS sd_initialize(BYTE lun)
{
    (void)lun;
    if (!done_sem) done_sem = xSemaphoreCreateBinary();
    stat = STA_NOINIT;
    if (BSP_SD_IsDetected() == SD_PRESENT && BSP_SD_Init() == MSD_OK) stat = 0;
    return stat;
}

static DRESULT sd_read(BYTE lun, BYTE *buff, DWORD sector, UINT count)
{
    (void)lun;
    while (count) {
        UINT n = count > CHUNK_SECTORS ? CHUNK_SECTORS : count;
        if (xfer(0, sector, n) != 0) return RES_ERROR;
        memcpy(buff, bounce, n * 512);
        buff += n * 512; sector += n; count -= n;
    }
    return RES_OK;
}

static DRESULT sd_write(BYTE lun, const BYTE *buff, DWORD sector, UINT count)
{
    (void)lun;
    while (count) {
        UINT n = count > CHUNK_SECTORS ? CHUNK_SECTORS : count;
        memcpy(bounce, buff, n * 512);
        if (xfer(1, sector, n) != 0) return RES_ERROR;
        buff += n * 512; sector += n; count -= n;
    }
    return RES_OK;
}

static DRESULT sd_ioctl(BYTE lun, BYTE cmd, void *buff)
{
    (void)lun;
    BSP_SD_CardInfo ci;
    if (stat & STA_NOINIT) return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC:        return wait_ready() == 0 ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT: BSP_SD_GetCardInfo(&ci); *(DWORD *)buff = ci.LogBlockNbr;  return RES_OK;
    case GET_SECTOR_SIZE:  BSP_SD_GetCardInfo(&ci); *(WORD *)buff  = (WORD)ci.LogBlockSize; return RES_OK;
    case GET_BLOCK_SIZE:   BSP_SD_GetCardInfo(&ci); *(DWORD *)buff = ci.LogBlockSize / 512; return RES_OK;
    default:               return RES_PARERR;
    }
}

const Diskio_drvTypeDef SD_Driver = { sd_initialize, sd_status, sd_read, sd_write, sd_ioctl };
