/*
 * SPDX-FileCopyrightText: 2025
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * TT Counter game parameters shared between C++ UI and C backend.
 */

#ifndef TT_COUNTER_GAME_PARAMS_H
#define TT_COUNTER_GAME_PARAMS_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================
 *  Game settings stored in NVS and adjustable from main screen
 * ============================================================ */
typedef struct {
    uint8_t  maxSetScore;       /* 1..99 — total wins (sets/parties) needed */
    bool     checkDeuce;        /* true = with balance (deuce), false = without */
    bool     vibroEnabled;      /* mirror of EV_VIBRO at startup */
    bool     displayOnDevice;   /* true = show score on watch (future), false = phone only */
    uint8_t  playMode;          /* 0 = button, 1 = intuitive (matches turbo) */
    bool     sideSwitchEnabled; /* true = switch sides at |N/2| */
    bool     touchEnabled;      /* true = touch zones active in game, false = buttons only */
    /* MPU / intuitive mode thresholds */
    int16_t  mainAngleDown;     /* Low Base Angle (e.g. -75) */
    uint16_t delayExitT90;      /* Delay Capture *100 (e.g. 3400) */
    uint16_t angle90Offset;     /* Low Capture Angle (e.g. 22) */
    uint16_t delayStartSet;     /* Delay Set in Value *100 (e.g. 3000) */
    uint16_t accelMax;          /* Upper Range Sensitivity *100 (e.g. 11500) */
    uint16_t accelGameOn;       /* Low Range Sensitivity *100 (e.g. 7000) */
    uint16_t markEndGameTick;   /* Capture Time *100 (e.g. 1500) */
} tt_counter_game_params_t;

/* Default values applied on first boot / after NVS erase */
#define TT_COUNTER_DEFAULT_MAX_SET_SCORE  21
#define TT_COUNTER_DEFAULT_CHECK_DEUCE    true
#define TT_COUNTER_DEFAULT_VIBRO_ENABLED  true
#define TT_COUNTER_DEFAULT_DISPLAY_DEVICE false
#define TT_COUNTER_DEFAULT_PLAY_MODE      1  /* 1 = intuitive, 0 = button */
#define TT_COUNTER_DEFAULT_SIDE_SWITCH    true
#define TT_COUNTER_DEFAULT_TOUCH_ENABLED  true

/* MPU / intuitive mode defaults */
#define TT_COUNTER_DEFAULT_MAIN_ANGLE_DOWN  -75
#define TT_COUNTER_DEFAULT_DELAY_EXIT_T90    3400
#define TT_COUNTER_DEFAULT_ANGLE_90_OFFSET   22
#define TT_COUNTER_DEFAULT_DELAY_START_SET   3000
#define TT_COUNTER_DEFAULT_ACCEL_MAX         11500
#define TT_COUNTER_DEFAULT_ACCEL_GAME_ON     7000
#define TT_COUNTER_DEFAULT_MARK_END_GAME     1500

/* ============================================================
 *  Global instance and accessors
 * ============================================================ */
extern tt_counter_game_params_t g_tt_counter_game_params;

/* Load/save to NVS (separate key "GAME_PARAMS") */
esp_err_t tt_counter_game_params_load(void);
esp_err_t tt_counter_game_params_save(void);

/* Apply current params to backend globals (turbo, vibro, etc.) */
void tt_counter_game_params_apply(void);

#ifdef __cplusplus
}
#endif

#endif /* TT_COUNTER_GAME_PARAMS_H */
