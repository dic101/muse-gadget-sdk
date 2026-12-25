#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Minimal 8-bit non-interlaced PNG decoder for small sprite sheets.
 * Supports color types 2 (RGB), 3 (Indexed + optional tRNS), and 6 (RGBA).
 * On success allocates *out_rgba (w * h * 4 bytes, freed with tat_png_free). */
bool tat_png_decode_rgba(const uint8_t *png, size_t len,
                         uint8_t **out_rgba, uint32_t *out_w, uint32_t *out_h);
void tat_png_free(void *p);
