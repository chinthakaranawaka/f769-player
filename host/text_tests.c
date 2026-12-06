#include <stdio.h>
#include <string.h>
#include <stddef.h>
size_t utf8_clean(char *dst, size_t dstsz, const char *src);
void ui_sanitize(char *s);
static int fails;
static void t(const char *in, size_t sz, const char *want)
{
    char out[64]; utf8_clean(out, sz, in);
    if (strcmp(out, want)) { fails++; printf("FAIL clean '%s' -> '%s' want '%s'\n", in, out, want); }
}
int main(void)
{
    t("Artist \xE2\x80\x93 Song", 64, "Artist \xE2\x80\x93 Song");            /* valid kept */
    t("Beyonc\xE9", 64, "Beyonc\xC3\xA9");                                 /* Latin-1 converted */
    t("a\x80" "b", 64, "a\xC2\x80" "b");                                    /* stray continuation */
    t("x\xE2\x80", 64, "x\xC3\xA2\xC2\x80");                                /* truncated sequence */
    t("tab\tnl\n", 64, "tab nl ");                                          /* controls -> spaces */
    t("\xED\xA0\x80", 64, "\xC3\xAD\xC2\xA0\xC2\x80");                      /* surrogate rejected */
    t("ab\xE2\x80\x93", 5, "ab");                                            /* never half a character */
    t("\xF0\x9F\x8E\xB5!", 64, "\xF0\x9F\x8E\xB5!");                        /* 4-byte emoji kept */
    char s[] = "ok\xE9\x80\xE2\x80\x93\x01";
    ui_sanitize(s);
    if (strcmp(s, "ok??\xE2\x80\x93 ")) { fails++; printf("FAIL sanitize '%s'\n", s); }
    printf(fails ? "%d TEXT CHECK(S) FAILED\n" : "all text tests passed\n", fails);
    return fails != 0;
}
