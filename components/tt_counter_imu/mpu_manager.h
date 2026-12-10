/*
 * SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

#ifndef MPU_MANAGER_H
#define MPU_MANAGER_H

#include "ble_tt_counter.h"

/* I2C init */
void start_i2c(void);

/* MPU tasks (called from app_main) */
void taskDataMPUpitch(void *arg);
void taskA_MAXfalse(void* arg);
void accelUp(uint16_t bit);
void taskPLayerWon(void *arg);
void taskLost(void *arg);
void taskSetOverA(void* arg);
void taskSetOverB(void* arg);
void taskExitSet(void* arg);
void taskStartSet(void* arg);
void taskTlow(void* arg);
void taskSetIn(void* arg);

#endif /* MPU_MANAGER_H */
