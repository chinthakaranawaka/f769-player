/* WM8994 headphone output through SAI1 block A with a circular DMA buffer fed from a block ring. */
#include "audio_out.h"
#include "stm32f769i_discovery_audio.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include <string.h>

extern SemaphoreHandle_t g_i2c_mutex;

/* DTCM is not cached: the DMA always sees what the CPU wrote */
static int16_t     dma_buf[2][AUDIO_BLOCK * 2]   __attribute__((section(".dtcm"), aligned(32)));
static audio_blk_t ring[AUDIO_RING_BLOCKS]       __attribute__((section(".dtcm"), aligned(32)));
static volatile uint32_t rd, wr;          /* rd: advanced by the ISR, wr: advanced by the player task */
static volatile uint32_t underruns;
static SemaphoreHandle_t space_sem;       /* given by the ISR each time a block is consumed */
static uint32_t cur_rate;
static uint8_t  running;

static void isr_half(int half)
{
    BaseType_t woken = pdFALSE;
    int16_t *dst = dma_buf[half];
    if (rd != wr) {
        audio_blk_t *b = &ring[rd % AUDIO_RING_BLOCKS];
        memcpy(dst, b->pcm, sizeof b->pcm);
        g_app.pos_ms = b->pos_ms;
        g_app.vu[0] = b->vu[0]; g_app.vu[1] = b->vu[1];
        for (int i = 0; i < SPECTRUM_BANDS; i++) g_app.spectrum[i] = b->spectrum[i];
        rd++;
    } else {
        memset(dst, 0, sizeof dma_buf[0]);
        if (g_app.state == PS_PLAYING) underruns++;
    }
    xSemaphoreGiveFromISR(space_sem, &woken);
    portYIELD_FROM_ISR(woken);
}
void BSP_AUDIO_OUT_HalfTransfer_CallBack(void)     { isr_half(0); }
void BSP_AUDIO_OUT_TransferComplete_CallBack(void) { isr_half(1); }
void BSP_AUDIO_OUT_Error_CallBack(void)            { }

uint32_t audio_out_rate(void)      { return cur_rate; }
uint32_t audio_out_underruns(void) { return underruns; }

void audio_out_flush(void)
{
    HAL_NVIC_DisableIRQ(DMA2_Stream1_IRQn);       /* SAI1_A TX DMA */
    rd = wr;
    memset(dma_buf, 0, sizeof dma_buf);
    HAL_NVIC_EnableIRQ(DMA2_Stream1_IRQn);
}

int audio_out_start(uint32_t rate, uint8_t volume)
{
    int rc = 0;
    if (!space_sem) space_sem = xSemaphoreCreateBinary();
    xSemaphoreTake(g_i2c_mutex, portMAX_DELAY);
    if (running) {
        BSP_AUDIO_OUT_Stop(CODEC_PDWN_SW);
        BSP_AUDIO_OUT_DeInit();
        running = 0;
    }
    rd = wr = 0;
    memset(dma_buf, 0, sizeof dma_buf);
    if (BSP_AUDIO_OUT_Init(OUTPUT_DEVICE_HEADPHONE, volume, rate) == AUDIO_OK) {
        /* stereo data in TDM slots 0 and 2 (headphone DAC); other settings give echo / wrong pitch */
        BSP_AUDIO_OUT_SetAudioFrameSlot(CODEC_AUDIOFRAME_SLOT_02);
        BSP_AUDIO_OUT_Play((uint16_t *)dma_buf, sizeof dma_buf);
        cur_rate = rate;
        running = 1;
    } else {
        rc = -1;
    }
    xSemaphoreGive(g_i2c_mutex);
    return rc;
}

audio_blk_t *audio_out_get_free(uint32_t timeout_ms)
{
    if (!running) { vTaskDelay(pdMS_TO_TICKS(timeout_ms)); return 0; }
    while (wr - rd >= AUDIO_RING_BLOCKS)
        if (xSemaphoreTake(space_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return 0;
    return &ring[wr % AUDIO_RING_BLOCKS];
}

void audio_out_commit(void) { wr++; }

void audio_out_set_volume(uint8_t volume)
{
    if (!running) return;
    xSemaphoreTake(g_i2c_mutex, portMAX_DELAY);
    BSP_AUDIO_OUT_SetVolume(volume);
    xSemaphoreGive(g_i2c_mutex);
}
