#include "at_parser.h"
#include <string.h>
#include <stdlib.h>

void at_parser_reset(at_parser_t *p) { p->data_left = 0; p->len = 0; }

void at_parser_feed(at_parser_t *p, const uint8_t *d, int n)
{
    while (n > 0) {
        if (p->data_left > 0) {                       /* inside a +IPD payload: pass through */
            int k = n < p->data_left ? n : p->data_left;
            if (p->on_data) p->on_data(p, d, k);
            p->data_left -= k; d += k; n -= k;
            continue;
        }
        char c = (char)*d++; n--;
        if (c == '\r') continue;
        if (c == '\n') {
            if (p->len) { p->line[p->len] = 0; p->len = 0; if (p->on_line) p->on_line(p, p->line); }
            continue;
        }
        if (p->len == 0) {
            if (c == ' ') continue;
            if (c == '>') { if (p->on_prompt) p->on_prompt(p); continue; }
        }
        if (c == ':' && p->len > 5 && memcmp(p->line, "+IPD,", 5) == 0) {
            p->line[p->len] = 0;
            /* "+IPD,<len>" or "+IPD,<id>,<len>[,ip,port]" : with CIPMUX=0 the first number is the length */
            p->data_left = atoi(p->line + 5);
            p->len = 0;
            continue;
        }
        if (p->len < (int)sizeof(p->line) - 1) p->line[p->len++] = c;
    }
}
