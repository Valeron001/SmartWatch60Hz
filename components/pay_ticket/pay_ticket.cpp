/*
 * SPDX-FileCopyrightText: 2025
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * Payment / subscription module (payTicket) implementation.
 *
 * Ported one-to-one from the Brookesia firmware.  Only the rendering part is
 * kept out of this component: the Uni UI shell draws the lock screen and calls
 * pay_ticket_try_code() / the getters below.
 */

#include "pay_ticket.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

/* ============================================================
 *  Constants
 * ============================================================ */
namespace {

constexpr const char *NVS_NAMESPACE = "pay_ticket";
constexpr const char *NVS_KEY       = "data_v1";

constexpr uint32_t SECONDS_PER_DAY  = 86400U;
constexpr uint32_t SUBSCRIPTION_SECONDS = 30U * SECONDS_PER_DAY;
constexpr uint32_t GRACE_SECONDS    = 2U * SECONDS_PER_DAY;

constexpr uint8_t MAX_FAILED_ATTEMPTS = 5;
constexpr uint32_t FIRST_LOCKOUT_MINUTES = 5;  /* doubles each time */

/*Тумблер включения модуля подписки здесь: true - запущен. Сначала Erase Flash!!! */
constexpr bool PAY_TICKET_MODULE_ENABLED = true;
/*************************************************************************************/
constexpr const char *DEFAULT_PHONE        = "+7-926-3740130";
constexpr const char *DEFAULT_EMAIL        = "ftor2000@gmail.com";
constexpr uint32_t     DEFAULT_FULL_AMOUNT   = 7000; /* полная стоимость устройства, руб. */
constexpr uint32_t     DEFAULT_FIRST_PAYMENT = 2500; /* первый взнос F1, руб. */
constexpr uint8_t      DEFAULT_PERIOD_COUNT  = 10;   /* количество периодов 30 дней до полной оплаты */

/* ============================================================
 *  Persistent data
 * ============================================================ */
struct pay_ticket_data_t {
    bool     enabled;            /* module enabled */
    uint32_t subscription_end;   /* unix time when current paid period ends */
    uint8_t  period_index;       /* 0..(period_count-1) index into unique_code4[] */
    uint8_t  period_count;       /* total number of 30-day periods until paid off */
    uint16_t unique_code4[16];   /* 4-digit codes displayed each period (max 16) */
    uint32_t full_amount;        /* full device cost, rubles */
    uint32_t first_payment;      /* first payment F1, rubles */
    char     amount[32];         /* current monthly payment as string */
    char     phone[32];
    char     email[64];

    /* brute-force protection */
    uint8_t  failed_attempts;
    uint32_t lockout_until;      /* unix time when the user may try again */
    uint32_t lockout_minutes;    /* current lockout duration (doubles each time) */
};

pay_ticket_data_t s_data = {};
bool s_initialized = false;

volatile bool s_lock_requested = false;
volatile bool s_lock_request_grace = false;

/* ============================================================
 *  Helpers
 * ============================================================ */
uint32_t get_now(void)
{
    time_t now = 0;
    time(&now);
    return static_cast<uint32_t>(now);
}

uint16_t generate_code4(void)
{
    uint32_t rnd = esp_random();
    return static_cast<uint16_t>(1000 + (rnd % 9000));
}

uint32_t compute_code6(uint16_t code4)
{
    double f = 0.0;
    double v = std::fabs(std::modf(std::sin(static_cast<double>(code4) / 1000.0) * 10.0, &f)) * 1000000.0;
    uint32_t code6 = static_cast<uint32_t>(std::trunc(v));
    code6 %= 1000000;
    return code6;
}

uint32_t compute_super_code6_from_mac(const uint8_t mac[6])
{
    uint32_t sum = 0;
    for (int i = 0; i < 6; ++i) {
        sum += mac[i];
    }
    double x = static_cast<double>(sum) / 1000.0;
    double f = 0.0;
    double v = std::fabs(std::modf(std::sin(x) * 10.0, &f)) * 1000000.0;
    uint32_t code6 = static_cast<uint32_t>(std::trunc(v));
    code6 %= 1000000;
    return code6;
}

/* ============================================================
 *  NVS persistence
 * ============================================================ */
void recalc_monthly_amount(void)
{
    uint32_t n = (s_data.period_count > 1) ? s_data.period_count : 2;
    uint32_t monthly = 0;
    if (s_data.full_amount > s_data.first_payment) {
        monthly = (s_data.full_amount - s_data.first_payment) / (n - 1);
    }
    snprintf(s_data.amount, sizeof(s_data.amount), "%lu", (unsigned long)monthly);
}

void init_defaults(uint32_t now)
{
    s_data.enabled = PAY_TICKET_MODULE_ENABLED;
    s_data.subscription_end = now + SUBSCRIPTION_SECONDS;
    s_data.period_index = 0;
    s_data.period_count = DEFAULT_PERIOD_COUNT;
    s_data.full_amount = DEFAULT_FULL_AMOUNT;
    s_data.first_payment = DEFAULT_FIRST_PAYMENT;
    for (int i = 0; i < 16; ++i) {
        s_data.unique_code4[i] = generate_code4();
    }
    recalc_monthly_amount();
    strlcpy(s_data.phone, DEFAULT_PHONE, sizeof(s_data.phone));
    strlcpy(s_data.email, DEFAULT_EMAIL, sizeof(s_data.email));
    s_data.failed_attempts = 0;
    s_data.lockout_until = 0;
    s_data.lockout_minutes = 0;
}

bool pay_ticket_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE("PayTicket", "nvs_open failed: %s", esp_err_to_name(err));
        return false;
    }
    bool ok = true;
    err = nvs_set_blob(h, NVS_KEY, &s_data, sizeof(s_data));
    if (err != ESP_OK) {
        ESP_LOGE("PayTicket", "nvs_set_blob failed: %s", esp_err_to_name(err));
        ok = false;
    }
    err = nvs_commit(h);
    if (err != ESP_OK) {
        ESP_LOGE("PayTicket", "nvs_commit failed: %s", esp_err_to_name(err));
        ok = false;
    }
    nvs_close(h);
    return ok;
}

bool is_locked_out(uint32_t *remaining_seconds)
{
    uint32_t now = get_now();
    if (s_data.lockout_until > now) {
        if (remaining_seconds) {
            *remaining_seconds = s_data.lockout_until - now;
        }
        return true;
    }
    if (remaining_seconds) {
        *remaining_seconds = 0;
    }
    return false;
}

void record_failure(void)
{
    s_data.failed_attempts++;
    if (s_data.failed_attempts >= MAX_FAILED_ATTEMPTS) {
        uint32_t minutes = (s_data.lockout_minutes == 0)
                               ? FIRST_LOCKOUT_MINUTES
                               : s_data.lockout_minutes * 2;
        s_data.lockout_minutes = minutes;
        s_data.lockout_until = get_now() + minutes * 60;
        s_data.failed_attempts = 0;
        ESP_LOGW("PayTicket", "Locked out for %lu minutes", (unsigned long)minutes);
    }
    pay_ticket_save();
}

void clear_failures(void)
{
    s_data.failed_attempts = 0;
    s_data.lockout_until = 0;
    s_data.lockout_minutes = 0;
    pay_ticket_save();
}

} // namespace

/* ============================================================
 *  Public API implementation
 * ============================================================ */
void pay_ticket_init(void)
{
    if (s_initialized) {
        return;
    }

    uint32_t now = get_now();

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE("PayTicket", "nvs_open failed: %s", esp_err_to_name(err));
        init_defaults(now);
        s_initialized = true;
        return;
    }

    size_t len = sizeof(s_data);
    err = nvs_get_blob(h, NVS_KEY, &s_data, &len);
    nvs_close(h);

    if (err != ESP_OK || len != sizeof(s_data)) {
        ESP_LOGW("PayTicket", "No valid pay_ticket data, initializing defaults");
        init_defaults(now);
        pay_ticket_save();
    } else {
        /* Recalculate monthly amount in case defaults changed or blob migrated. */
        recalc_monthly_amount();
        ESP_LOGI("PayTicket", "Loaded subscription_end=%lu period=%u/%u enabled=%d amount=%s",
                 (unsigned long)s_data.subscription_end, s_data.period_index,
                 s_data.period_count, s_data.enabled, s_data.amount);
    }

    s_initialized = true;
}

bool pay_ticket_provisioning_needed(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return true;
    }
    size_t len = 0;
    const esp_err_t err = nvs_get_blob(h, NVS_KEY, nullptr, &len);
    nvs_close(h);
    return err != ESP_OK || len != sizeof(pay_ticket_data_t);
}

void pay_ticket_get_defaults(uint32_t *full_amount, uint32_t *first_payment,
                             uint8_t *period_count)
{
    if (full_amount) {
        *full_amount = DEFAULT_FULL_AMOUNT;
    }
    if (first_payment) {
        *first_payment = DEFAULT_FIRST_PAYMENT;
    }
    if (period_count) {
        *period_count = DEFAULT_PERIOD_COUNT;
    }
}

bool pay_ticket_provision_paid(void)
{
    if (!pay_ticket_provisioning_needed()) {
        return false;
    }

    const uint32_t now = get_now();
    init_defaults(now);
    s_data.enabled = false;
    s_data.period_index = s_data.period_count;
    s_data.subscription_end = now + SUBSCRIPTION_SECONDS;
    if (!pay_ticket_save()) {
        s_initialized = false;
        return false;
    }
    s_initialized = true;
    ESP_LOGI("PayTicket", "Provisioned: fully paid, lock disabled");
    return true;
}

bool pay_ticket_provision_subscription(uint32_t full_amount,
                                       uint32_t first_payment,
                                       uint8_t period_count)
{
    if (period_count < 2 || period_count > 16) {
        return false;
    }
    if (full_amount == 0 || full_amount <= first_payment) {
        return false;
    }
    if (!pay_ticket_provisioning_needed()) {
        return false;
    }

    const uint32_t now = get_now();
    init_defaults(now);
    s_data.enabled = true;
    s_data.full_amount = full_amount;
    s_data.first_payment = first_payment;
    s_data.period_count = period_count;
    s_data.period_index = 0;
    s_data.subscription_end = now + SUBSCRIPTION_SECONDS;
    for (int i = 0; i < 16; ++i) {
        s_data.unique_code4[i] = generate_code4();
    }
    recalc_monthly_amount();
    s_data.failed_attempts = 0;
    s_data.lockout_until = 0;
    s_data.lockout_minutes = 0;
    if (!pay_ticket_save()) {
        s_initialized = false;
        return false;
    }
    s_initialized = true;
    ESP_LOGI("PayTicket", "Provisioned: full=%lu first=%lu periods=%u amount=%s",
             (unsigned long)full_amount, (unsigned long)first_payment,
             period_count, s_data.amount);
    return true;
}

bool pay_ticket_should_block(bool *in_grace_period)
{
    if (!s_initialized) {
        pay_ticket_init();
    }
    if (!s_data.enabled) {
        if (in_grace_period) *in_grace_period = false;
        return false;
    }

    uint32_t now = get_now();
    if (now < s_data.subscription_end) {
        if (in_grace_period) *in_grace_period = false;
        return false;
    }

    if (now < s_data.subscription_end + GRACE_SECONDS) {
        if (in_grace_period) *in_grace_period = true;
        return true;
    }

    if (in_grace_period) *in_grace_period = false;
    return true;
}

void pay_ticket_show_lock_screen(bool in_grace_period)
{
    s_lock_request_grace = in_grace_period;
    s_lock_requested = true;
}

void pay_ticket_lock_screen_run(bool in_grace_period)
{
    pay_ticket_show_lock_screen(in_grace_period);
}

bool pay_ticket_take_lock_request(bool *in_grace_period)
{
    if (!s_lock_requested) {
        return false;
    }
    s_lock_requested = false;
    if (in_grace_period) {
        *in_grace_period = s_lock_request_grace;
    }
    return true;
}

void pay_ticket_set_enabled(bool enabled)
{
    if (!s_initialized) pay_ticket_init();
    s_data.enabled = enabled;
    pay_ticket_save();
}

bool pay_ticket_is_enabled(void)
{
    if (!s_initialized) pay_ticket_init();
    return s_data.enabled;
}

uint16_t pay_ticket_get_unique_code4(void)
{
    if (!s_initialized) pay_ticket_init();
    if (s_data.period_index >= s_data.period_count || s_data.period_index >= 16) {
        return 0;
    }
    return s_data.unique_code4[s_data.period_index];
}

void pay_ticket_set_financial_params(uint32_t full_amount, uint32_t first_payment, uint8_t period_count)
{
    if (!s_initialized) pay_ticket_init();

    s_data.full_amount = full_amount;
    s_data.first_payment = first_payment;
    s_data.period_count = (period_count > 0 && period_count <= 16) ? period_count : DEFAULT_PERIOD_COUNT;
    s_data.period_index = 0;

    for (int i = 0; i < 16; ++i) {
        s_data.unique_code4[i] = generate_code4();
    }

    recalc_monthly_amount();
    s_data.failed_attempts = 0;
    s_data.lockout_until = 0;
    s_data.lockout_minutes = 0;
    pay_ticket_save();
}

void pay_ticket_advance_period(void)
{
    if (!s_initialized) pay_ticket_init();

    uint8_t next_index = s_data.period_index + 1;
    uint8_t last_active_index = (s_data.period_count > 1) ? (s_data.period_count - 2) : 0;

    if (next_index > last_active_index || next_index >= 16) {
        /* Last payment received: subscription is fully paid off. */
        s_data.enabled = false;
        s_data.period_index = s_data.period_count;
        s_data.subscription_end = get_now() + SUBSCRIPTION_SECONDS;
        s_data.failed_attempts = 0;
        s_data.lockout_until = 0;
        s_data.lockout_minutes = 0;
        pay_ticket_save();
        ESP_LOGI("PayTicket", "Final period paid. Disabling subscription lock.");
        return;
    }

    s_data.period_index = next_index;
    s_data.subscription_end = get_now() + SUBSCRIPTION_SECONDS;
    s_data.failed_attempts = 0;
    s_data.lockout_until = 0;
    s_data.lockout_minutes = 0;
    recalc_monthly_amount();
    pay_ticket_save();
}

void pay_ticket_get_info(pay_ticket_info_t *out)
{
    if (!out) {
        return;
    }
    if (!s_initialized) pay_ticket_init();

    out->period_index = s_data.period_index;
    out->period_count = s_data.period_count;
    out->code4 = pay_ticket_get_unique_code4();
    out->full_amount = s_data.full_amount;
    out->first_payment = s_data.first_payment;
    out->amount = s_data.amount;
    out->phone = s_data.phone;
    out->email = s_data.email;
}

bool pay_ticket_lockout_remaining(uint32_t *remaining_seconds)
{
    if (!s_initialized) pay_ticket_init();
    return is_locked_out(remaining_seconds);
}

uint8_t pay_ticket_attempts_left(void)
{
    if (!s_initialized) pay_ticket_init();
    if (s_data.failed_attempts >= MAX_FAILED_ATTEMPTS) {
        return 0;
    }
    return (uint8_t)(MAX_FAILED_ATTEMPTS - s_data.failed_attempts);
}

pay_ticket_code_result_t pay_ticket_try_code(uint32_t code6)
{
    if (!s_initialized) pay_ticket_init();
    if (is_locked_out(nullptr)) {
        return PAY_TICKET_CODE_INVALID;
    }

    const uint32_t expected = compute_code6(pay_ticket_get_unique_code4());

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    const uint32_t super_expected = compute_super_code6_from_mac(mac);

    if (code6 == super_expected) {
        clear_failures();
        /* Full unlock: disable the subscription module completely. */
        s_data.enabled = false;
        s_data.period_index = s_data.period_count;
        pay_ticket_save();
        ESP_LOGI("PayTicket", "Super code accepted; module disabled");
        return PAY_TICKET_CODE_SUPER;
    }

    if (code6 == expected) {
        clear_failures();
        pay_ticket_advance_period();
        return PAY_TICKET_CODE_OK;
    }

    record_failure();
    return PAY_TICKET_CODE_INVALID;
}
