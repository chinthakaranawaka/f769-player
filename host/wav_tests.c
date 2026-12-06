/* Host tests for the WAV header parser (App/tags.c wav_read). usage: wav_tests <files...> expected as name:rate:ch:bits:ok */
#include "tags.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int mrd(void *c, uint32_t off, void *buf, uint32_t n) { FILE *f = c; fseek(f, off, SEEK_SET); return (int)fread(buf, 1, n, f); }
int main(int argc, char **argv)
{
    int fails = 0;
    for (int i = 1; i < argc; i++) {
        char fn[200]; unsigned rate, ch, bits, ok;
        sscanf(argv[i], "%199[^:]:%u:%u:%u:%u", fn, &rate, &ch, &bits, &ok);
        FILE *f = fopen(fn, "rb"); fseek(f, 0, SEEK_END);
        rd_t r = { mrd, f, (uint32_t)ftell(f) };
        static track_meta_t m; wav_info_t wi; const char *why = "";
        tags_read(&r, &m);
        int fmt_wav = m.format && !strcmp(m.format, "WAV/RIFF");
        memset(&m, 0, sizeof m);
        int rc = wav_read(&r, &wi, &m, &why);
        int pass = fmt_wav && (ok ? (rc == 0 && wi.rate == rate && wi.channels == ch && wi.bits == bits) : rc != 0);
        printf("%-14s %s rc=%d fmt=%u %u Hz %u ch %u bit data=%u dur=%u ms title='%s' artist='%s' %s\n", fn, pass ? "ok  " : "FAIL",
               rc, wi.fmt, wi.rate, wi.channels, wi.bits, wi.data_size, m.dur_ms, m.title, m.artist, rc ? why : "");
        fails += !pass;
        fclose(f);
    }
    printf(fails ? "%d WAV CHECK(S) FAILED\n" : "all WAV tests passed\n", fails);
    return fails != 0;
}
