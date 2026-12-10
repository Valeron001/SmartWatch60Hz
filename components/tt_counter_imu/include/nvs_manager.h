/*
 * SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

#ifndef NVS_MANAGER_H
#define NVS_MANAGER_H

#include "ble_tt_counter.h"

/* NVS read/write */
esp_err_t write_to_NVS(void);
esp_err_t read_to_NVS(void);

/* Calibration message to phone */
void send_calib_message_to_phone(const char* mess);

/* Payment timer init (creates ns_timer) */
esp_err_t nvs_payment_timer_init(void);

#endif /* NVS_MANAGER_H */
