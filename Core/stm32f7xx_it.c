/* Interrupt handlers. */
#include "stm32f7xx_hal.h"
#include "stm32f769i_discovery.h"
#include "stm32f769i_discovery_audio.h"
#include "stm32f769i_discovery_sd.h"
#include "stm32f769i_discovery_lcd.h"
#include "FreeRTOS.h"
#include "task.h"

extern SAI_HandleTypeDef   haudio_out_sai;
extern SD_HandleTypeDef    uSdHandle;
extern LTDC_HandleTypeDef  hltdc_discovery;
extern DSI_HandleTypeDef   hdsi_discovery;
extern DMA2D_HandleTypeDef hdma2d_discovery;
extern void xPortSysTickHandler(void);

/* pick the stack the fault happened on (task PSP or main MSP) and hand the frame to fault_report() */
__attribute__((naked, used)) void fault_entry(void)
{
    __asm volatile(
        "tst lr, #4      \n"
        "ite eq          \n"
        "mrseq r0, msp   \n"
        "mrsne r0, psp   \n"
        "mov r1, lr      \n"
        "b fault_report  \n");
}

void NMI_Handler(void)        { }
__attribute__((naked)) void HardFault_Handler(void)  { __asm volatile("b fault_entry"); }
__attribute__((naked)) void MemManage_Handler(void)  { __asm volatile("b fault_entry"); }
__attribute__((naked)) void BusFault_Handler(void)   { __asm volatile("b fault_entry"); }
__attribute__((naked)) void UsageFault_Handler(void) { __asm volatile("b fault_entry"); }
void DebugMon_Handler(void)   { }

/* one tick source for both the HAL and FreeRTOS */
void SysTick_Handler(void)
{
    HAL_IncTick();
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) xPortSysTickHandler();
}

void DMA2_Stream1_IRQHandler(void) { HAL_DMA_IRQHandler(haudio_out_sai.hdmatx); }   /* SAI1_A audio out */
void DMA2_Stream0_IRQHandler(void) { HAL_DMA_IRQHandler(uSdHandle.hdmarx); }        /* SD read  */
void DMA2_Stream5_IRQHandler(void) { HAL_DMA_IRQHandler(uSdHandle.hdmatx); }        /* SD write */
void SDMMC2_IRQHandler(void)       { HAL_SD_IRQHandler(&uSdHandle); }
void LTDC_IRQHandler(void)         { HAL_LTDC_IRQHandler(&hltdc_discovery); }
void DSI_IRQHandler(void)          { HAL_DSI_IRQHandler(&hdsi_discovery); }
void DMA2D_IRQHandler(void)        { HAL_DMA2D_IRQHandler(&hdma2d_discovery); }
