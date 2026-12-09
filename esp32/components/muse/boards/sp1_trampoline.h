/* SP1 slice 1+2: QMI8658 counting task for the Waveshare S3 1.8 board.
 * Serial-only surface for the hand-slap gate; workout UI/commands are
 * slice 3. Started from the board init after bsp_i2c_init(). */
#pragma once
#include "driver/i2c_master.h"
#include "esp_err.h"

esp_err_t sp1_trampoline_start(i2c_master_bus_handle_t bus);
