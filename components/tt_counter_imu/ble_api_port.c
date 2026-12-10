#include "ble_api.h"

#include "ble_tt_counter.h"
#include "uni_ttcounter_ble.h"

void ble_api_init(void)
{
}

void ble_api_start_advertising(void)
{
}

void ble_api_stop_advertising(void)
{
}

void ble_api_shutdown(ble_api_shutdown_cb_t cb)
{
    if (cb) {
        cb();
    }
}

bool ble_api_is_connected(void)
{
    return uni_ttc_ble_is_connected();
}

uint16_t ble_api_get_conn_id(void)
{
    return ble_api_is_connected() ? 1 : 0xFFFF;
}

bool ble_api_set_char_value(ble_char_t ch, const uint8_t *data, uint16_t len)
{
    return uni_ttc_ble_set_char_value((uint8_t)ch, data, len);
}

bool ble_api_send_notification(ble_char_t ch, const uint8_t *data, uint16_t len)
{
    if (!uni_ttc_ble_is_connected()) {
        return false;
    }
    return !uni_ttc_ble_send_notification((uint8_t)ch, data, len);
}

uint16_t ble_api_get_char_value(ble_char_t ch, uint8_t *out, uint16_t out_len)
{
    (void)ch;
    (void)out;
    (void)out_len;
    return 0;
}

void ble_api_on_write(ble_char_t ch, ble_api_write_cb_t cb)
{
    (void)ch;
    (void)cb;
}

void ble_api_ota_set_info(const char *info, int len)
{
    (void)info;
    (void)len;
}
