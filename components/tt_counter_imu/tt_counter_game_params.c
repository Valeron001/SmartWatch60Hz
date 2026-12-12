/*
 * SPDX-FileCopyrightText: 2025
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * TT Counter game parameters — NVS persistence and backend apply.
 */

#include "tt_counter_game_params.h"
#include "nvs_manager.h"
#include "ble_tt_counter.h"

#include "esp_log.h"

/* Global settings instance */
tt_counter_game_params_t g_tt_counter_game_params = {
    .maxSetScore      = TT_COUNTER_DEFAULT_MAX_SET_SCORE,
    .checkDeuce       = TT_COUNTER_DEFAULT_CHECK_DEUCE,
    .vibroEnabled     = TT_COUNTER_DEFAULT_VIBRO_ENABLED,
    .displayOnDevice  = TT_COUNTER_DEFAULT_DISPLAY_DEVICE,
    .playMode         = TT_COUNTER_DEFAULT_PLAY_MODE,
    .sideSwitchEnabled= TT_COUNTER_DEFAULT_SIDE_SWITCH,
    .touchEnabled     = TT_COUNTER_DEFAULT_TOUCH_ENABLED,
    .mainAngleDown    = TT_COUNTER_DEFAULT_MAIN_ANGLE_DOWN,
    .delayExitT90     = TT_COUNTER_DEFAULT_DELAY_EXIT_T90,
    .angle90Offset    = TT_COUNTER_DEFAULT_ANGLE_90_OFFSET,
    .delayStartSet    = TT_COUNTER_DEFAULT_DELAY_START_SET,
    .accelMax         = TT_COUNTER_DEFAULT_ACCEL_MAX,
    .accelGameOn      = TT_COUNTER_DEFAULT_ACCEL_GAME_ON,
    .markEndGameTick  = TT_COUNTER_DEFAULT_MARK_END_GAME,
};

#define GAME_PARAMS_NVS_KEY  "GAME_PARAMS"

esp_err_t tt_counter_game_params_load(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        ESP_LOGW("GAME_PARAMS", "NVS open failed (%s), using defaults", esp_err_to_name(err));
        return err;
    }

    size_t size = sizeof(tt_counter_game_params_t);
    err = nvs_get_blob(handle, GAME_PARAMS_NVS_KEY, &g_tt_counter_game_params, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW("GAME_PARAMS", "No saved params, using defaults");
        /* Write defaults for next boot */
        nvs_close(handle);
        tt_counter_game_params_save();
        return ESP_OK;
    } else if (err != ESP_OK) {
        ESP_LOGE("GAME_PARAMS", "NVS read failed (%s), using defaults", esp_err_to_name(err));
        nvs_close(handle);
        return err;
    }

    nvs_close(handle);

    /* Clamp maxSetScore to 1..99 and force odd */
    if (g_tt_counter_game_params.maxSetScore < 1 || g_tt_counter_game_params.maxSetScore > 99) {
        g_tt_counter_game_params.maxSetScore = TT_COUNTER_DEFAULT_MAX_SET_SCORE;
    }
    if ((g_tt_counter_game_params.maxSetScore % 2) == 0) {
        g_tt_counter_game_params.maxSetScore--;
        if (g_tt_counter_game_params.maxSetScore < 1) {
            g_tt_counter_game_params.maxSetScore = 1;
        }
    }

    /* Normalise boolean fields that may contain garbage from older NVS blobs. */
    g_tt_counter_game_params.touchEnabled =
        (g_tt_counter_game_params.touchEnabled != 0) ? 1 : 0;

    /* Clamp MPU values to sensible ranges */
    if (g_tt_counter_game_params.mainAngleDown < -180 || g_tt_counter_game_params.mainAngleDown > 180) {
        g_tt_counter_game_params.mainAngleDown = TT_COUNTER_DEFAULT_MAIN_ANGLE_DOWN;
    }
    if (g_tt_counter_game_params.delayExitT90 < TT_COUNTER_DEFAULT_DELAY_EXIT_T90 ||
        g_tt_counter_game_params.delayExitT90 > 10000) {
        g_tt_counter_game_params.delayExitT90 = TT_COUNTER_DEFAULT_DELAY_EXIT_T90;
    }
    if (g_tt_counter_game_params.angle90Offset > 90) {
        g_tt_counter_game_params.angle90Offset = TT_COUNTER_DEFAULT_ANGLE_90_OFFSET;
    }
    if (g_tt_counter_game_params.delayStartSet < 100 || g_tt_counter_game_params.delayStartSet > 10000) {
        g_tt_counter_game_params.delayStartSet = TT_COUNTER_DEFAULT_DELAY_START_SET;
    }
    if (g_tt_counter_game_params.accelMax > 65500) {
        g_tt_counter_game_params.accelMax = TT_COUNTER_DEFAULT_ACCEL_MAX;
    }
    if (g_tt_counter_game_params.accelGameOn > 65500) {
        g_tt_counter_game_params.accelGameOn = TT_COUNTER_DEFAULT_ACCEL_GAME_ON;
    }
    if (g_tt_counter_game_params.markEndGameTick < 100 || g_tt_counter_game_params.markEndGameTick > 10000) {
        g_tt_counter_game_params.markEndGameTick = TT_COUNTER_DEFAULT_MARK_END_GAME;
    }

    ESP_LOGI("GAME_PARAMS", "Loaded: maxSetScore=%u deuce=%d vibro=%d display=%d mode=%u touch=%d",
             g_tt_counter_game_params.maxSetScore,
             (int)g_tt_counter_game_params.checkDeuce,
             (int)g_tt_counter_game_params.vibroEnabled,
             (int)g_tt_counter_game_params.displayOnDevice,
             g_tt_counter_game_params.playMode,
             (int)g_tt_counter_game_params.touchEnabled);

    return ESP_OK;
}

esp_err_t tt_counter_game_params_save(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE("GAME_PARAMS", "NVS open failed (%s)", esp_err_to_name(err));
        return err;
    }

    /* Normalise booleans before saving so the stored blob is always clean. */
    g_tt_counter_game_params.touchEnabled =
        (g_tt_counter_game_params.touchEnabled != 0) ? 1 : 0;

    err = nvs_set_blob(handle, GAME_PARAMS_NVS_KEY, &g_tt_counter_game_params, sizeof(tt_counter_game_params_t));
    if (err != ESP_OK) {
        ESP_LOGE("GAME_PARAMS", "NVS write failed (%s)", esp_err_to_name(err));
        nvs_close(handle);
        return err;
    }

    err = nvs_commit(handle);
    if (err != ESP_OK) {
        ESP_LOGE("GAME_PARAMS", "NVS commit failed (%s)", esp_err_to_name(err));
    }

    nvs_close(handle);
    ESP_LOGI("GAME_PARAMS", "Saved: maxSetScore=%u deuce=%d vibro=%d display=%d mode=%u touch=%d",
             g_tt_counter_game_params.maxSetScore,
             (int)g_tt_counter_game_params.checkDeuce,
             (int)g_tt_counter_game_params.vibroEnabled,
             (int)g_tt_counter_game_params.displayOnDevice,
             g_tt_counter_game_params.playMode,
             (int)g_tt_counter_game_params.touchEnabled);
    return err;
}

void tt_counter_game_params_apply(void)
{
    /* playMode: 1=intuitive (turbo=true), 0=button (turbo=false) */
    //turbo = (g_tt_counter_game_params.playMode != 0);

    /* vibroEnabled mirrors EV_VIBRO bit */
    if (xEventGroup != NULL) {
        if (g_tt_counter_game_params.vibroEnabled) {
            xEventGroupSetBits(xEventGroup, EV_VIBRO);
        } else {
            xEventGroupClearBits(xEventGroup, EV_VIBRO);
        }
    }

    /* MPU / intuitive mode thresholds — sync from NVS struct to backend globals */
    extern int16_t mainAngleDown;
    extern uint16_t delayExitT90;
    extern uint16_t angle_90offset;
    extern uint16_t delayStartSet;
    extern uint16_t accelMax;
    extern uint16_t accelGameOn;
    extern uint16_t markEndGameTick;

    mainAngleDown     = g_tt_counter_game_params.mainAngleDown;
    delayExitT90      = g_tt_counter_game_params.delayExitT90;
    angle_90offset    = g_tt_counter_game_params.angle90Offset;
    delayStartSet     = g_tt_counter_game_params.delayStartSet;
    accelMax          = g_tt_counter_game_params.accelMax;
    accelGameOn       = g_tt_counter_game_params.accelGameOn;
    markEndGameTick   = g_tt_counter_game_params.markEndGameTick;

    ESP_LOGI("GAME_PARAMS", "Applied to backend: turbo=%d vibro=%d angleDown=%d delayExit=%u",
             (int)turbo, (int)g_tt_counter_game_params.vibroEnabled,
             (int)mainAngleDown, delayExitT90);
}
