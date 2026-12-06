/* ESP-01 (ESP8266 AT firmware) driver on UART5: PC12 = TX, PD2 = RX, PJ14 = module reset. */
#ifndef ESP_AT_H
#define ESP_AT_H
#include <stdint.h>

typedef void (*esp_rx_cb_t)(const uint8_t *d, int n);

int  esp_init(uint32_t fast_baud);                 /* reset module, find it, switch to fast_baud. 0 = ok */
int  esp_join(const char *ssid, const char *pass, char *ip, int ipsz);
int  esp_tcp_open(const char *host, int port, int ssl);
int  esp_tcp_send(const void *data, int len);
void esp_tcp_close(void);
int  esp_tcp_is_open(void);
void esp_set_rx_cb(esp_rx_cb_t cb);
int  esp_poll(void);                               /* pump received bytes; returns number processed */
uint32_t esp_baud(void);
#endif
