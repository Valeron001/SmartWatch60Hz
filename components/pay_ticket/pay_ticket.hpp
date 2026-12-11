/*
 * SPDX-FileCopyrightText: 2025
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * Payment / subscription module (payTicket).
 *
 * Works independently of the TT Counter app.  When the module is enabled from
 * NVS, it blocks the watch on boot with a full-screen lock screen.  The user
 * must communicate the displayed 4-digit code to the developer and enter the
 * returned 6-digit code to continue.
 *
 * The Uni UI shell owns the actual lock-screen rendering (there is no LVGL in
 * this firmware); this component owns the subscription state machine, the
 * NVS storage and the code verification.
 */

#pragma once

#include <cstdint>
#include <cstddef>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the module: read NVS blob, create defaults if missing.
 *
 * Must be called after nvs_flash_init() and after system time is available.
 */
void pay_ticket_init(void);

/**
 * @brief Check whether the lock screen should be shown.
 *
 * @param[out] in_grace_period  true if we are in the 2-day grace period
 *                              (screen shown with "continue" button).
 *
 * @return true if the lock screen should be displayed.
 */
bool pay_ticket_should_block(bool *in_grace_period);

/**
 * @brief Request the lock screen.  The Uni UI shell polls the request with
 *        pay_ticket_take_lock_request() and shows the blocking screen.
 */
void pay_ticket_show_lock_screen(bool in_grace_period);

/**
 * @brief Compatibility alias for pay_ticket_show_lock_screen().
 */
void pay_ticket_lock_screen_run(bool in_grace_period);

/**
 * @brief Consume a pending lock-screen request.
 */
bool pay_ticket_take_lock_request(bool *in_grace_period);

/**
 * @brief Enable or disable the module at runtime and persist the setting.
 */
void pay_ticket_set_enabled(bool enabled);
bool pay_ticket_is_enabled(void);

/**
 * @brief Return the current 4-digit code to be displayed on the lock screen.
 */
uint16_t pay_ticket_get_unique_code4(void);

/**
 * @brief Manually add a paid period (useful for debugging / testing).
 */
void pay_ticket_advance_period(void);

/**
 * @brief Update the financial parameters of the subscription.
 *
 * full_amount      - total device cost in rubles
 * first_payment    - first payment F1 in rubles
 * period_count     - number of 30-day periods until paid off
 *
 * The monthly payment is recalculated as:
 *   (full_amount - first_payment) / (period_count - 1)
 * period_index is reset to 0, and new 4-digit codes are generated.
 */
void pay_ticket_set_financial_params(uint32_t full_amount, uint32_t first_payment, uint8_t period_count);

/* ============================================================
 *  First-boot provisioning
 * ============================================================ */

/**
 * @brief Return true when the persistent pay-ticket blob is missing or invalid.
 *
 * This is a read-only check: it never creates defaults and never calls
 * pay_ticket_init().  The hidden first-boot setup screen is shown only when
 * this returns true.  Once any valid blob is stored, provisioning is no longer
 * available.
 */
bool pay_ticket_provisioning_needed(void);

/**
 * @brief Read the compile-time defaults without touching NVS.
 */
void pay_ticket_get_defaults(uint32_t *full_amount, uint32_t *first_payment,
                             uint8_t *period_count);

/**
 * @brief Provision the device as fully paid: the lock is disabled forever.
 *        Returns false if a valid blob already exists.
 */
bool pay_ticket_provision_paid(void);

/**
 * @brief Provision an installment plan.
 *
 * full_amount   - total device cost, rubles
 * first_payment - first payment F1, rubles
 * period_count  - number of 30-day periods (2..16)
 *
 * Starts a fresh 30-day period from the current time, generates new 4-digit
 * codes and stores everything in NVS.  Returns false if a valid blob already
 * exists or the parameters are invalid.
 */
bool pay_ticket_provision_subscription(uint32_t full_amount,
                                       uint32_t first_payment,
                                       uint8_t period_count);

/**
 * @brief Snapshot of the data shown by the lock screen.
 *
 * The string pointers remain valid for the lifetime of the module.
 */
typedef struct {
    uint8_t period_index;
    uint8_t period_count;
    uint16_t code4;
    uint32_t full_amount;
    uint32_t first_payment;
    const char *amount;
    const char *phone;
    const char *email;
} pay_ticket_info_t;

void pay_ticket_get_info(pay_ticket_info_t *out);

typedef enum {
    PAY_TICKET_CODE_INVALID = 0,
    PAY_TICKET_CODE_OK = 1,
    PAY_TICKET_CODE_SUPER = 2,
} pay_ticket_code_result_t;

/**
 * @brief Verify an entered 6-digit code.
 *
 * A correct regular code advances the subscription by one 30-day period.
 * A correct super code disables the module completely.
 * A wrong code increments the brute-force failure counter.
 */
pay_ticket_code_result_t pay_ticket_try_code(uint32_t code6);

/**
 * @brief Check whether code entry is temporarily locked out.
 *
 * @param[out] remaining_seconds  seconds until the next attempt is allowed.
 */
bool pay_ticket_lockout_remaining(uint32_t *remaining_seconds);

/**
 * @brief Number of attempts left before the next lockout.
 */
uint8_t pay_ticket_attempts_left(void);

#ifdef __cplusplus
}
#endif
