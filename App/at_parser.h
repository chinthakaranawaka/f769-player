/* Byte-stream parser for ESP8266/ESP32 AT firmware responses (hardware independent). */
#ifndef AT_PARSER_H
#define AT_PARSER_H
#include <stdint.h>

typedef struct at_parser {
    void (*on_line)(struct at_parser *p, const char *line);          /* one text line, CR/LF stripped */
    void (*on_data)(struct at_parser *p, const uint8_t *d, int n);   /* +IPD payload bytes */
    void (*on_prompt)(struct at_parser *p);                          /* '>' after AT+CIPSEND */
    void *user;
    int   data_left;
    int   len;
    char  line[160];
} at_parser_t;

void at_parser_reset(at_parser_t *p);
void at_parser_feed(at_parser_t *p, const uint8_t *d, int n);
#endif
