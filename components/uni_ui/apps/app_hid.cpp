#include "uni_app.h"
#include "uni_hid_host.h"
#include "uni_scene.h"

#include <stdio.h>
#include <string.h>

namespace {

constexpr int ROW_Y0 = 96;
constexpr int ROW_H = 44;
constexpr int ROW_STEP = 50;
constexpr int ROW_X = 18;
constexpr int ROW_W = 374;
constexpr int BTN_Y = 300;
constexpr int BTN_H = 46;
constexpr int EV_MAIN_Y = 352;
constexpr int EV_DEC_Y = 382;
constexpr int EV_H1_Y = 412;
constexpr int EV_H2_Y = 442;
constexpr int EV_CNT_Y = 472;
constexpr int EV_H = 28;

uni_scene::Scene *scene;
uni_scene::Node status_lbl;
uni_scene::Node rows[UNI_HID_MAX_DEVICES];
uni_scene::Node scan_btn;
uni_scene::Node disc_btn;
uni_scene::Node ev_main;
uni_scene::Node ev_dec;
uni_scene::Node ev_h1;
uni_scene::Node ev_h2;
uni_scene::Node ev_cnt;
bool built;

char shown_status[96];
char shown_row[UNI_HID_MAX_DEVICES][48];
bool shown_row_vis[UNI_HID_MAX_DEVICES];
bool shown_scan_vis;
bool shown_disc_vis;
char shown_main[48];
char shown_dec[48];
char shown_h1[48];
char shown_h2[48];
char shown_cnt[48];

const char *key_name(uint8_t k)
{
    switch (k) {
    case 0x28: return "ENTER";
    case 0x29: return "ESC";
    case 0x2A: return "BKSP";
    case 0x2B: return "TAB";
    case 0x2C: return "SPACE";
    case 0x4F: return "RIGHT";
    case 0x50: return "LEFT";
    case 0x51: return "DOWN";
    case 0x52: return "UP";
    case 0x80: return "VOL+";
    case 0x81: return "VOL-";
    case 0xE2: return "MUTE";
    default: return nullptr;
    }
}

void decode_report(const uni_hid_report_t &r, char *out, size_t n)
{
    out[0] = '\0';
    if (r.report_len == 0) {
        return;
    }
    const int len = r.report_len > UNI_HID_MAX_REPORT ? UNI_HID_MAX_REPORT
                                                       : r.report_len;
    bool any = false;
    for (int i = 0; i < len; i++) {
        if (r.data[i] != 0) {
            any = true;
        }
    }
    if (!any) {
        snprintf(out, n, "RELEASED");
        return;
    }
    if (strcmp(r.usage, "KEYBOARD") == 0 && len >= 3) {
        for (int i = 2; i < len; i++) {
            const uint8_t k = r.data[i];
            if (!k) {
                continue;
            }
            const char *nm = key_name(k);
            char tmp[16];
            if (nm) {
                snprintf(tmp, sizeof(tmp), "%s ", nm);
            } else {
                snprintf(tmp, sizeof(tmp), "K%02X ", k);
            }
            const size_t used = strlen(out);
            snprintf(out + used, n - used, "%s", tmp);
        }
        if (r.data[0]) {
            const size_t used = strlen(out);
            snprintf(out + used, n - used, "MOD %02X", r.data[0]);
        }
        if (out[0] == '\0') {
            snprintf(out, n, "MOD %02X", r.data[0]);
        }
        return;
    }
    if (strcmp(r.usage, "CCONTROL") == 0) {
        uint32_t bits = 0;
        for (int i = 0; i < len && i < 4; i++) {
            bits |= (uint32_t)r.data[i] << (8 * i);
        }
        snprintf(out, n, "BITS 0x%X", (unsigned)bits);
        return;
    }
    snprintf(out, n, "%s", r.usage);
}

void fmt_report(const uni_hid_report_t &r, int max_bytes, char *out, size_t n)
{
    const int len = r.report_len > UNI_HID_MAX_REPORT ? UNI_HID_MAX_REPORT
                                                       : r.report_len;
    const int show = len > max_bytes ? max_bytes : len;
    char hex[40];
    hex[0] = '\0';
    for (int i = 0; i < show; i++) {
        const size_t used = strlen(hex);
        snprintf(hex + used, sizeof(hex) - used, "%02X ", r.data[i]);
    }
    snprintf(out, n, "%s %s", r.usage, hex);
}

void set_text_if_changed(uni_scene::Node node, char *cache, size_t cache_size,
                         const char *text)
{
    if (strcmp(cache, text) == 0) {
        return;
    }
    snprintf(cache, cache_size, "%s", text);
    scene->set_text(node, cache);
}

void set_visible_if_changed(uni_scene::Node node, bool &cache, bool visible)
{
    if (cache == visible) {
        return;
    }
    cache = visible;
    scene->set_visible(node, visible);
}

void connect_pressed(void *user)
{
    const int index = (int)(uintptr_t)user;
    uni_hid_host_connect(index);
    uni_app_request_redraw();
}

void build(void)
{
    if (built) {
        return;
    }
    scene = uni_scene::create_psram_scene();
    if (!scene) {
        return;
    }
    const uni_scene::Node root = scene->root();

    uni_scene::Node title = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(title, {18, 14, 374, 44});
    scene->set_text(title, "HID TEST");
    scene->set_font(title, &uni_font_cyr36);
    scene->set_text_color(title, UI_COLOR_GREEN);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    status_lbl = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(status_lbl, {18, 58, 374, 30});
    scene->set_text(status_lbl, "");
    scene->set_font(status_lbl, &uni_font_cyr24);
    scene->set_text_color(status_lbl, UI_COLOR_BLUE);
    scene->set_text_align(status_lbl, uni_scene::TextAlign::Center);

    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        rows[i] = scene->create(root, uni_scene::Kind::Button);
        scene->set_rect(rows[i], {ROW_X, ROW_Y0 + i * ROW_STEP, ROW_W, ROW_H});
        const uni_scene::Style style = {UI_COLOR_BAR, UI_COLOR_DIM,
                                        UI_COLOR_FG, 10, 1};
        scene->set_style(rows[i], style);
        scene->set_font(rows[i], &uni_font_cyr24);
        scene->set_text_align(rows[i], uni_scene::TextAlign::Center);
        scene->set_text(rows[i], "");
        scene->set_visible(rows[i], false);
        scene->set_on_event(rows[i], [](void *user, uni_scene::Node,
                                        uni_scene::EventCode code, int, int,
                                        int) {
            if (code == uni_scene::EventCode::Pressed) {
                connect_pressed(user);
                return true;
            }
            return false;
        }, (void *)(uintptr_t)i);
    }

    scan_btn = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(scan_btn, {ROW_X, BTN_Y, ROW_W, BTN_H});
    const uni_scene::Style scan_style = {UI_COLOR_BLUE, UI_COLOR_BG,
                                         UI_COLOR_BG, 12, 0};
    scene->set_style(scan_btn, scan_style);
    scene->set_font(scan_btn, &uni_font_cyr24);
    scene->set_text(scan_btn, "SCAN");
    scene->set_on_event(scan_btn, [](void *, uni_scene::Node,
                                     uni_scene::EventCode code, int, int,
                                     int) {
        if (code == uni_scene::EventCode::Pressed) {
            uni_hid_host_scan_restart();
            uni_app_request_redraw();
            return true;
        }
        return false;
    }, nullptr);

    disc_btn = scene->create(root, uni_scene::Kind::Button);
    scene->set_rect(disc_btn, {ROW_X, BTN_Y, ROW_W, BTN_H});
    const uni_scene::Style disc_style = {ui_color_be(183, 28, 28), UI_COLOR_BG,
                                         UI_COLOR_BG, 12, 0};
    scene->set_style(disc_btn, disc_style);
    scene->set_font(disc_btn, &uni_font_cyr24);
    scene->set_text(disc_btn, "DISCONNECT");
    scene->set_visible(disc_btn, false);
    scene->set_on_event(disc_btn, [](void *, uni_scene::Node,
                                     uni_scene::EventCode code, int, int,
                                     int) {
        if (code == uni_scene::EventCode::Pressed) {
            uni_hid_host_disconnect();
            uni_app_request_redraw();
            return true;
        }
        return false;
    }, nullptr);

    ev_main = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(ev_main, {18, EV_MAIN_Y, 374, EV_H});
    scene->set_font(ev_main, &uni_font_cyr24);
    scene->set_text_color(ev_main, UI_COLOR_FG);
    scene->set_text_align(ev_main, uni_scene::TextAlign::Center);
    scene->set_text(ev_main, "NO INPUT");

    ev_dec = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(ev_dec, {18, EV_DEC_Y, 374, EV_H});
    scene->set_font(ev_dec, &uni_font_cyr24);
    scene->set_text_color(ev_dec, UI_COLOR_GREEN);
    scene->set_text_align(ev_dec, uni_scene::TextAlign::Center);
    scene->set_text(ev_dec, "");

    ev_h1 = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(ev_h1, {18, EV_H1_Y, 374, EV_H});
    scene->set_font(ev_h1, &uni_font_cyr24);
    scene->set_text_color(ev_h1, UI_COLOR_DIM);
    scene->set_text_align(ev_h1, uni_scene::TextAlign::Center);
    scene->set_text(ev_h1, "");

    ev_h2 = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(ev_h2, {18, EV_H2_Y, 374, EV_H});
    scene->set_font(ev_h2, &uni_font_cyr24);
    scene->set_text_color(ev_h2, UI_COLOR_DIM);
    scene->set_text_align(ev_h2, uni_scene::TextAlign::Center);
    scene->set_text(ev_h2, "");

    ev_cnt = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(ev_cnt, {18, EV_CNT_Y, 374, EV_H});
    scene->set_font(ev_cnt, &uni_font_cyr24);
    scene->set_text_color(ev_cnt, UI_COLOR_DIM);
    scene->set_text_align(ev_cnt, uni_scene::TextAlign::Center);
    scene->set_text(ev_cnt, "");

    shown_status[0] = '\0';
    shown_main[0] = '\0';
    shown_dec[0] = '\0';
    shown_h1[0] = '\0';
    shown_h2[0] = '\0';
    shown_cnt[0] = '\0';
    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        shown_row[i][0] = '\0';
        shown_row_vis[i] = false;
    }
    shown_scan_vis = true;
    shown_disc_vis = false;

    built = true;
}

void notify_cb(void)
{
    uni_app_request_redraw();
}

void update_view(void)
{
    if (!scene) {
        return;
    }
    uni_hid_snapshot_t snap;
    uni_hid_host_get(&snap);

    const bool connected = snap.state == UNI_HID_STATE_CONNECTED;
    const bool connecting = snap.state == UNI_HID_STATE_CONNECTING;

    char status[96];
    if (connected) {
        snprintf(status, sizeof(status), "CONNECTED: %s",
                 snap.device_name[0] ? snap.device_name : "HID");
    } else if (connecting) {
        snprintf(status, sizeof(status), "%s",
                 snap.status[0] ? snap.status : "CONNECTING...");
    } else if (snap.state == UNI_HID_STATE_SCANNING) {
        snprintf(status, sizeof(status), "%s",
                 snap.status[0] && strcmp(snap.status, "SCANNING...") != 0
                     ? snap.status
                     : "SCANNING...");
    } else {
        snprintf(status, sizeof(status), "%s",
                 snap.status[0] ? snap.status : "IDLE");
    }
    set_text_if_changed(status_lbl, shown_status, sizeof(shown_status), status);

    const bool show_rows = !connected && !connecting;
    for (int i = 0; i < UNI_HID_MAX_DEVICES; i++) {
        const bool vis = show_rows && i < snap.device_count;
        set_visible_if_changed(rows[i], shown_row_vis[i], vis);
        if (vis) {
            char text[48];
            snprintf(text, sizeof(text), "%s  %d",
                     snap.devices[i].name, (int)snap.devices[i].rssi);
            set_text_if_changed(rows[i], shown_row[i], sizeof(shown_row[i]),
                                text);
        }
    }

    set_visible_if_changed(scan_btn, shown_scan_vis, !connected && !connecting);
    set_visible_if_changed(disc_btn, shown_disc_vis, connected);

    if (snap.report_count > 0) {
        char main_txt[48];
        fmt_report(snap.history[0], 4, main_txt, sizeof(main_txt));
        set_text_if_changed(ev_main, shown_main, sizeof(shown_main), main_txt);

        char dec[48];
        decode_report(snap.history[0], dec, sizeof(dec));
        set_text_if_changed(ev_dec, shown_dec, sizeof(shown_dec), dec);

        char h1[96] = "";
        if (snap.report_count >= 2) {
            char body[48];
            fmt_report(snap.history[1], 2, body, sizeof(body));
            snprintf(h1, sizeof(h1), "#%lu %s",
                     (unsigned long)(snap.report_count - 1), body);
        }
        set_text_if_changed(ev_h1, shown_h1, sizeof(shown_h1), h1);

        char h2[96] = "";
        if (snap.report_count >= 3) {
            char body[48];
            fmt_report(snap.history[2], 2, body, sizeof(body));
            snprintf(h2, sizeof(h2), "#%lu %s",
                     (unsigned long)(snap.report_count - 2), body);
        }
        set_text_if_changed(ev_h2, shown_h2, sizeof(shown_h2), h2);

        char cnt[48];
        snprintf(cnt, sizeof(cnt), "RX %lu  PRESS %lu",
                 (unsigned long)snap.report_count,
                 (unsigned long)snap.press_count);
        set_text_if_changed(ev_cnt, shown_cnt, sizeof(shown_cnt), cnt);
    }
}

}  // namespace

void ui_hid_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    build();
    uni_hid_host_set_notify_cb(notify_cb);
    if (!uni_hid_host_acquire()) {
        if (scene) {
            scene->set_text(status_lbl, "ACQUIRE FAILED");
            scene->set_text_color(status_lbl, UI_COLOR_PINK);
        }
    }
    uni_app_request_redraw();
}

void ui_hid_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    uni_hid_host_set_notify_cb(nullptr);
    uni_hid_host_release();
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
        built = false;
    }
}

uint32_t ui_hid_app_idle_timeout(ui_app_ctx_t *ctx)
{
    (void)ctx;
    uni_hid_snapshot_t snap;
    uni_hid_host_get(&snap);
    if (snap.state == UNI_HID_STATE_CONNECTED ||
        snap.state == UNI_HID_STATE_CONNECTING) {
        return 0;
    }
    return 45 * 1000;
}

void ui_hid_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) {
        return;
    }
    if (!ctx->snapshot) {
        update_view();
        scene->update(ctx->now_us);
    }
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(ctx->theme->bg);
    scene->emit(ui);
}

bool ui_hid_app_touch(ui_app_ctx_t *ctx, int phase, uint16_t id, int x, int y,
                      int dx, int dy)
{
    (void)ctx;
    (void)id;
    if (!scene) {
        return false;
    }
    uni_scene::TouchPhase p;
    if (phase == UI_TOUCH_DOWN) {
        p = uni_scene::TouchPhase::Down;
    } else if (phase == UI_TOUCH_MOVE) {
        p = uni_scene::TouchPhase::Move;
    } else if (phase == UI_TOUCH_UP) {
        p = uni_scene::TouchPhase::Up;
    } else if (phase == UI_TOUCH_CANCEL) {
        p = uni_scene::TouchPhase::Cancel;
    } else {
        return false;
    }
    const bool handled = scene->dispatch_touch(p, x, y, dx, dy);
    if (scene->consume_redraw()) {
        uni_app_request_redraw();
    }
    return handled;
}
