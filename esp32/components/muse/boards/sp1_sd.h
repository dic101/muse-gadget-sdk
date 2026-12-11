/* SP1 microSD probe: mount FAT (SDMMC 1-bit) read-only-ish, report
 * capacity + root entries. No format, ever. Games/assets later. */
#pragma once
#include <stdbool.h>
#include "esp_err.h"
esp_err_t sp1_sd_start(void);
/* Human status for Settings > SP1, e.g. "16 GB, 12 files" / "no card". */
void sp1_sd_status(char *buf, int n);
bool sp1_sd_mounted(void);
