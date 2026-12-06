#include "esp_at.h"
#include "at_parser.h"
#include "app.h"
#include "stm32f7xx_hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

#define RING_SIZE 16384
#define EV_OK      0x01
#define EV_ERROR   0x02
#define EV_FAIL    0x04
#define EV_PROMPT  0x08
#define EV_SENDOK  0x10
#define EV_CLOSED  0x20
#define EV_CONNECT 0x40
#define EV_READY   0x80

static UART_HandleTypeDef huart;
static DMA_HandleTypeDef  hdma_rx;
/* circular DMA target in DTCM (never cached) */
static uint8_t ring[RING_SIZE] __attribute__((section(".dtcm"), aligned(32)));
static uint32_t ring_tail;
static at_parser_t parser;
static volatile uint32_t events;
static esp_rx_cb_t rx_cb;
static uint8_t link_open;
static uint32_t cur_baud;
static char ip_str[20];

static void on_line(at_parser_t *p, const char *l)
{
    (void)p;
    if (!strcmp(l, "OK")) events |= EV_OK;
    else if (!strcmp(l, "ERROR")) events |= EV_ERROR;
    else if (!strcmp(l, "FAIL")) events |= EV_FAIL;
    else if (!strcmp(l, "SEND OK")) events |= EV_SENDOK;
    else if (!strcmp(l, "SEND FAIL")) events |= EV_ERROR;
    else if (!strcmp(l, "CONNECT")) { events |= EV_CONNECT; link_open = 1; }
    else if (!strcmp(l, "ALREADY CONNECTED")) { events |= EV_CONNECT; link_open = 1; }
    else if (!strcmp(l, "CLOSED")) { events |= EV_CLOSED; link_open = 0; }
    else if (!strcmp(l, "ready")) events |= EV_READY;
    else if (!strncmp(l, "+CIFSR:STAIP,\"", 14)) {
        snprintf(ip_str, sizeof ip_str, "%s", l + 14);
        char *q = strchr(ip_str, '"'); if (q) *q = 0;
    }
}
static void on_data(at_parser_t *p, const uint8_t *d, int n) { (void)p; if (rx_cb) rx_cb(d, n); }
static void on_prompt(at_parser_t *p) { (void)p; events |= EV_PROMPT; }

static void uart_open(uint32_t baud)
{
    if (huart.Instance) { HAL_UART_DMAStop(&huart); HAL_UART_DeInit(&huart); }
    huart.Instance = UART5;
    huart.Init.BaudRate = baud;
    huart.Init.WordLength = UART_WORDLENGTH_8B;
    huart.Init.StopBits = UART_STOPBITS_1;
    huart.Init.Parity = UART_PARITY_NONE;
    huart.Init.Mode = UART_MODE_TX_RX;
    huart.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart.Init.OverSampling = UART_OVERSAMPLING_16;
    huart.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    /* no overrun detection: a late poll must never stall the receiver */
    huart.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_RXOVERRUNDISABLE_INIT;
    huart.AdvancedInit.OverrunDisable = UART_ADVFEATURE_OVERRUN_DISABLE;
    HAL_UART_Init(&huart);
    memset(ring, 0, sizeof ring);
    HAL_UART_Receive_DMA(&huart, ring, RING_SIZE);
    ring_tail = 0;
    at_parser_reset(&parser);
    cur_baud = baud;
}

void HAL_UART_MspInit(UART_HandleTypeDef *h)
{
    if (h->Instance != UART5) return;
    GPIO_InitTypeDef g = { 0 };
    RCC_PeriphCLKInitTypeDef clk = { 0 };
    clk.PeriphClockSelection = RCC_PERIPHCLK_UART5;
    clk.Uart5ClockSelection = RCC_UART5CLKSOURCE_SYSCLK;      /* 216 MHz: accurate 921600 baud */
    HAL_RCCEx_PeriphCLKConfig(&clk);
    __HAL_RCC_UART5_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();
    g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_PULLUP; g.Speed = GPIO_SPEED_FREQ_VERY_HIGH; g.Alternate = GPIO_AF8_UART5;
    g.Pin = GPIO_PIN_12; HAL_GPIO_Init(GPIOC, &g);
    g.Pin = GPIO_PIN_2;  HAL_GPIO_Init(GPIOD, &g);
    hdma_rx.Instance = DMA1_Stream0;
    hdma_rx.Init.Channel = DMA_CHANNEL_4;
    hdma_rx.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma_rx.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_rx.Init.MemInc = DMA_MINC_ENABLE;
    hdma_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_rx.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    hdma_rx.Init.Mode = DMA_CIRCULAR;
    hdma_rx.Init.Priority = DMA_PRIORITY_VERY_HIGH;
    hdma_rx.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
    HAL_DMA_Init(&hdma_rx);
    __HAL_LINKDMA(h, hdmarx, hdma_rx);
    /* no UART or DMA interrupts are used: the ring is polled */
}

int esp_poll(void)
{
    uint32_t head = RING_SIZE - __HAL_DMA_GET_COUNTER(&hdma_rx);
    int total = 0;
    if (head >= RING_SIZE) head = 0;
    while (ring_tail != head) {
        uint32_t n = head > ring_tail ? head - ring_tail : RING_SIZE - ring_tail;
        at_parser_feed(&parser, ring + ring_tail, (int)n);
        ring_tail = (ring_tail + n) % RING_SIZE;
        total += (int)n;
    }
    return total;
}

static uint32_t wait_ev(uint32_t mask, uint32_t timeout_ms)
{
    uint32_t t0 = HAL_GetTick();
    for (;;) {
        esp_poll();
        if (events & mask) return events & mask;
        if (HAL_GetTick() - t0 >= timeout_ms) return 0;
        vTaskDelay(1);
    }
}

static void tx(const void *d, int n) { HAL_UART_Transmit(&huart, (uint8_t *)d, (uint16_t)n, 2000); }

/* send a command, wait for OK (returns 0) or ERROR/FAIL/timeout (returns -1) */
static int cmd(const char *c, uint32_t timeout_ms)
{
    events &= ~(EV_OK | EV_ERROR | EV_FAIL);
    tx(c, (int)strlen(c)); tx("\r\n", 2);
    return wait_ev(EV_OK | EV_ERROR | EV_FAIL, timeout_ms) == EV_OK ? 0 : -1;
}

static void hard_reset(void)
{
    GPIO_InitTypeDef g = { 0 };
    __HAL_RCC_GPIOJ_CLK_ENABLE();
    g.Pin = GPIO_PIN_14; g.Mode = GPIO_MODE_OUTPUT_PP; g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOJ, &g);
    HAL_GPIO_WritePin(GPIOJ, GPIO_PIN_14, GPIO_PIN_RESET);
    vTaskDelay(pdMS_TO_TICKS(100));
    HAL_GPIO_WritePin(GPIOJ, GPIO_PIN_14, GPIO_PIN_SET);
    vTaskDelay(pdMS_TO_TICKS(1500));                 /* boot ROM chatter at 74880 baud, then "ready" */
}

uint32_t esp_baud(void) { return cur_baud; }
void esp_set_rx_cb(esp_rx_cb_t cb) { rx_cb = cb; }
int  esp_tcp_is_open(void) { return link_open; }

int esp_init(uint32_t fast_baud)
{
    static const uint32_t probe[] = { 115200, 9600, 57600, 74880 };
    char buf[48];
    int found = 0;
    parser.on_line = on_line; parser.on_data = on_data; parser.on_prompt = on_prompt;
    link_open = 0;
    hard_reset();
    for (unsigned i = 0; i < sizeof probe / sizeof probe[0] && !found; i++) {
        uart_open(probe[i]);
        for (int k = 0; k < 3 && !found; k++) found = cmd("AT", 300) == 0;
    }
    if (!found) return -1;
    cmd("ATE0", 500);
    if (fast_baud && fast_baud != cur_baud) {
        uint32_t old = cur_baud;
        snprintf(buf, sizeof buf, "AT+UART_CUR=%lu,8,1,0,0", (unsigned long)fast_baud);
        if (cmd(buf, 500) == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            uart_open(fast_baud);
            if (cmd("AT", 300) != 0 && cmd("AT", 300) != 0) {    /* module did not follow: start over, stay slow */
                hard_reset();
                uart_open(old);
                if (cmd("AT", 500) != 0) return -1;
                cmd("ATE0", 500);
            }
        }
    }
    if (cmd("AT+CWMODE_CUR=1", 1000) != 0) cmd("AT+CWMODE=1", 1000);
    cmd("AT+CIPMUX=0", 500);
    app_log("esp: module found, %lu baud\r\n", (unsigned long)cur_baud);
    return 0;
}

static void quote(char *dst, int dsz, const char *s)
{
    int i = 0;
    for (; *s && i < dsz - 2; s++) {
        if (*s == '"' || *s == ',' || *s == '\\') dst[i++] = '\\';
        dst[i++] = *s;
    }
    dst[i] = 0;
}

int esp_join(const char *ssid, const char *pass, char *ip, int ipsz)
{
    char q1[80], q2[140], buf[240];
    quote(q1, sizeof q1, ssid); quote(q2, sizeof q2, pass);
    snprintf(buf, sizeof buf, "AT+CWJAP_CUR=\"%s\",\"%s\"", q1, q2);
    if (cmd(buf, 20000) != 0) {
        snprintf(buf, sizeof buf, "AT+CWJAP=\"%s\",\"%s\"", q1, q2);
        if (cmd(buf, 20000) != 0) return -1;
    }
    ip_str[0] = 0;
    cmd("AT+CIFSR", 2000);
    snprintf(ip, (size_t)ipsz, "%s", ip_str);
    return 0;
}

int esp_tcp_open(const char *host, int port, int ssl)
{
    char buf[200];
    if (link_open) esp_tcp_close();
    if (ssl) {
        cmd("AT+CIPSSLSIZE=4096", 500);                   /* ESP8266 AT 1.x only; ESP32 answers ERROR, which is fine */
        /* SNI: tells shared HTTPS hosts which site we want. ESP-AT 2.x+ (ESP32); old ESP8266 firmware answers ERROR */
        snprintf(buf, sizeof buf, "AT+CIPSSLCSNI=\"%s\"", host);
        cmd(buf, 500);
    }
    snprintf(buf, sizeof buf, "AT+CIPSTART=\"%s\",\"%s\",%d", ssl ? "SSL" : "TCP", host, port);
    events &= ~(EV_CONNECT | EV_CLOSED);
    if (cmd(buf, 15000) != 0 && !(events & EV_CONNECT)) return -1;
    link_open = 1;
    return 0;
}

int esp_tcp_send(const void *data, int len)
{
    char buf[32];
    snprintf(buf, sizeof buf, "AT+CIPSEND=%d\r\n", len);
    events &= ~(EV_PROMPT | EV_SENDOK | EV_ERROR | EV_FAIL | EV_OK);
    tx(buf, (int)strlen(buf));
    if (!(wait_ev(EV_PROMPT | EV_ERROR, 3000) & EV_PROMPT)) return -1;
    events &= ~(EV_SENDOK | EV_ERROR | EV_FAIL);
    tx(data, len);
    return (wait_ev(EV_SENDOK | EV_ERROR | EV_FAIL, 8000) & EV_SENDOK) ? 0 : -1;
}

void esp_tcp_close(void)
{
    if (link_open) cmd("AT+CIPCLOSE", 2000);
    link_open = 0;
}
