/* Text cleaning for anything shown on screen. LVGL assumes valid UTF-8; invalid bytes
 * (Latin-1 titles from radio stations, FAT file names) make its label code overrun memory. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* length of the valid UTF-8 sequence at s (1..4), or 0 if it is not valid */
static int utf8_seq(const uint8_t *s)
{
    uint32_t c;
    int n;
    if (s[0] < 0x80) return 1;
    if (s[0] >= 0xC2 && s[0] <= 0xDF) { n = 2; c = s[0] & 0x1F; }
    else if (s[0] >= 0xE0 && s[0] <= 0xEF) { n = 3; c = s[0] & 0x0F; }
    else if (s[0] >= 0xF0 && s[0] <= 0xF4) { n = 4; c = s[0] & 0x07; }
    else return 0;
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) return 0;           /* also stops at the terminating NUL */
        c = (c << 6) | (s[i] & 0x3F);
    }
    if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c <= 0xDFFF)) return 0;
    return n;
}

/* Copy src to dst as valid UTF-8: valid sequences are kept, any other byte is taken as
 * Latin-1 and re-encoded, control characters become spaces. Never cuts a character in half.
 * Returns the length written. */
size_t utf8_clean(char *dst, size_t dstsz, const char *src)
{
    const uint8_t *s = (const uint8_t *)src;
    size_t o = 0;
    if (!dstsz) return 0;
    while (*s) {
        int n = utf8_seq(s);
        uint8_t enc[4];
        int en;
        if (n) { memcpy(enc, s, (size_t)n); en = n; s += n; }
        else { enc[0] = (uint8_t)(0xC0 | (*s >> 6)); enc[1] = (uint8_t)(0x80 | (*s & 0x3F)); en = 2; s++; }
        if (en == 1 && enc[0] < 0x20) enc[0] = ' ';
        if (o + (size_t)en >= dstsz) break;
        memcpy(dst + o, enc, (size_t)en);
        o += (size_t)en;
    }
    dst[o] = 0;
    return o;
}

/* In-place variant for fixed buffers: invalid bytes become '?', control characters spaces. */
void ui_sanitize(char *str)
{
    uint8_t *s = (uint8_t *)str;
    while (*s) {
        int n = utf8_seq(s);
        if (!n) { *s++ = '?'; continue; }
        if (n == 1 && *s < 0x20) *s = ' ';
        s += n;
    }
}
