/* Minimal 8-bit non-interlaced PNG decoder for Marble Maze sprite sheets.
 * Uses ESP32-S3 ROM miniz on firmware (zero flash/RAM overhead) and zlib on host. */
#include "tat_png.h"

#include <stdlib.h>
#include <string.h>

#ifdef TAT_HOST_BUILD
#include <zlib.h>
static void *png_alloc(size_t n) { return malloc(n); }
void tat_png_free(void *p) { free(p); }
static bool png_inflate(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len)
{
    uLongf out_n = (uLongf)dst_len;
    return uncompress(dst, &out_n, src, (uLong)src_len) == Z_OK && out_n == (uLongf)dst_len;
}
#else
#include "esp_heap_caps.h"
#include "miniz.h"
static void *png_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void tat_png_free(void *p) { heap_caps_free(p); }
static bool png_inflate(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len)
{
    /* Allocate tinfl_decompressor (~11 KB) in PSRAM rather than on the caller's stack:
     * ESP_LV_ADAPTER_DEFAULT_STACK_SIZE is only 8 KB, so tinfl_decompress_mem_to_mem()
     * overflows the LVGL task stack when Marble Maze loads ball.png/flag.png. */
    tinfl_decompressor *r = (tinfl_decompressor *)png_alloc(sizeof(tinfl_decompressor));
    if (!r) return false;
    tinfl_init(r);
    size_t in_n = src_len;
    size_t out_n = dst_len;
    tinfl_status st = tinfl_decompress(
        r, src, &in_n, dst, dst, &out_n,
        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    tat_png_free(r);
    return st == TINFL_STATUS_DONE && out_n == dst_len;
}
#endif

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint8_t paeth(uint8_t a, uint8_t b, uint8_t c)
{
    int p = (int)a + (int)b - (int)c;
    int pa = abs(p - (int)a);
    int pb = abs(p - (int)b);
    int pc = abs(p - (int)c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

bool tat_png_decode_rgba(const uint8_t *png, size_t len,
                         uint8_t **out_rgba, uint32_t *out_w, uint32_t *out_h)
{
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (!png || len < 8 + 12 + 13 || memcmp(png, sig, 8) != 0) return false;

    uint32_t w = 0, h = 0;
    uint8_t bd = 0, ct = 0, comp = 0, filt = 0, inter = 0;
    typedef struct {
        uint8_t plte[256 * 3];
        uint8_t trns[256];
    } png_pal_t;
    png_pal_t *pal = (png_pal_t *)png_alloc(sizeof(png_pal_t));
    if (!pal) return false;
    int plte_n = 0;
    memset(pal->trns, 255, sizeof(pal->trns));

    uint8_t *idat = NULL;
    size_t idat_len = 0, idat_cap = 0;
    bool got_ihdr = false, got_iend = false;

    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = be32(png + pos);
        const uint8_t *ctype = png + pos + 4;
        const uint8_t *cdata = png + pos + 8;
        if (pos + 12 + (size_t)clen > len) goto fail;

        if (memcmp(ctype, "IHDR", 4) == 0) {
            if (clen != 13) goto fail;
            w = be32(cdata);
            h = be32(cdata + 4);
            bd = cdata[8];
            ct = cdata[9];
            comp = cdata[10];
            filt = cdata[11];
            inter = cdata[12];
            got_ihdr = true;
        } else if (memcmp(ctype, "PLTE", 4) == 0) {
            if (clen > sizeof(pal->plte) || (clen % 3) != 0) goto fail;
            memcpy(pal->plte, cdata, clen);
            plte_n = (int)(clen / 3);
        } else if (memcmp(ctype, "tRNS", 4) == 0) {
            if (ct == 3) {
                size_t n = clen < sizeof(pal->trns) ? clen : sizeof(pal->trns);
                memcpy(pal->trns, cdata, n);
            }
        } else if (memcmp(ctype, "IDAT", 4) == 0) {
            if (idat_len + clen > idat_cap) {
                size_t ncap = idat_cap ? idat_cap * 2 : 512;
                while (ncap < idat_len + clen) ncap *= 2;
                uint8_t *nb = (uint8_t *)png_alloc(ncap);
                if (!nb) goto fail;
                if (idat) {
                    memcpy(nb, idat, idat_len);
                    tat_png_free(idat);
                }
                idat = nb;
                idat_cap = ncap;
            }
            memcpy(idat + idat_len, cdata, clen);
            idat_len += clen;
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            got_iend = true;
            break;
        }
        pos += 12 + (size_t)clen;
    }

    if (!got_ihdr || !got_iend || !idat || w == 0 || h == 0 || w > 512 || h > 512) goto fail;
    if (bd != 8 || comp != 0 || filt != 0 || inter != 0) goto fail;

    uint32_t bpp = 0;
    if (ct == 6) bpp = 4;
    else if (ct == 2) bpp = 3;
    else if (ct == 3 && plte_n > 0) bpp = 1;
    else goto fail;

    size_t stride = (size_t)w * bpp;
    size_t raw_len = (stride + 1) * (size_t)h;
    uint8_t *raw = (uint8_t *)png_alloc(raw_len);
    if (!raw) goto fail;

    if (!png_inflate(idat, idat_len, raw, raw_len)) {
        tat_png_free(raw);
        goto fail;
    }
    tat_png_free(idat);
    idat = NULL;

    /* Unfilter scanlines in place. */
    uint8_t *prev = NULL;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * (stride + 1);
        uint8_t f = row[0];
        uint8_t *px = row + 1;
        if (f > 4) {
            tat_png_free(raw);
            goto fail;
        }
        for (size_t x = 0; x < stride; x++) {
            uint8_t a = (x >= bpp) ? px[x - bpp] : 0;
            uint8_t b = prev ? prev[x] : 0;
            uint8_t c = (prev && x >= bpp) ? prev[x - bpp] : 0;
            uint8_t v = px[x];
            if (f == 1) px[x] = (uint8_t)(v + a);
            else if (f == 2) px[x] = (uint8_t)(v + b);
            else if (f == 3) px[x] = (uint8_t)(v + (((unsigned)a + (unsigned)b) >> 1));
            else if (f == 4) px[x] = (uint8_t)(v + paeth(a, b, c));
        }
        prev = px;
    }

    uint8_t *rgba = (uint8_t *)png_alloc((size_t)w * (size_t)h * 4);
    if (!rgba) {
        tat_png_free(raw);
        goto fail;
    }
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *px = raw + (size_t)y * (stride + 1) + 1;
        uint8_t *dst = rgba + (size_t)y * (size_t)w * 4;
        for (uint32_t x = 0; x < w; x++) {
            if (ct == 6) {
                memcpy(dst + x * 4, px + x * 4, 4);
            } else if (ct == 2) {
                dst[x * 4 + 0] = px[x * 3 + 0];
                dst[x * 4 + 1] = px[x * 3 + 1];
                dst[x * 4 + 2] = px[x * 3 + 2];
                dst[x * 4 + 3] = 255;
            } else {
                uint8_t idx = px[x];
                if (idx < plte_n) {
                    dst[x * 4 + 0] = pal->plte[idx * 3 + 0];
                    dst[x * 4 + 1] = pal->plte[idx * 3 + 1];
                    dst[x * 4 + 2] = pal->plte[idx * 3 + 2];
                    dst[x * 4 + 3] = pal->trns[idx];
                } else {
                    memset(dst + x * 4, 0, 4);
                }
            }
        }
    }
    tat_png_free(raw);
    tat_png_free(pal);
    *out_rgba = rgba;
    *out_w = w;
    *out_h = h;
    return true;

fail:
    tat_png_free(idat);
    tat_png_free(pal);
    return false;
}
