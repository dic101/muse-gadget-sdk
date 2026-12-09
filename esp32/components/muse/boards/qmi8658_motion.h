/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once
#include "driver/i2c_master.h"
#include "muse_motion_core.h"

esp_err_t muse_qmi8658_enable(i2c_master_bus_handle_t bus, bool enable);
/* SP1 counting config: +/-4 g, 125 Hz normal mode (CTRL2=0x16), accel only.
 * Read then returns milli-g at 8192 LSB/g. Mutually exclusive with the
 * pose config above; last enable wins. */
esp_err_t muse_qmi8658_enable_counting(i2c_master_bus_handle_t bus);
esp_err_t muse_qmi8658_read(muse_motion_sample_t *out);
