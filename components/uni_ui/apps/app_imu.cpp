#include "uni_app.h"
#include "uni_imu.h"
#include "uni_scene.h"

#include <math.h>
#include <stdio.h>

namespace {

constexpr int SURFACE_X = 18;
constexpr int SURFACE_Y = 92;
constexpr int SURFACE_W = 374;
constexpr int SURFACE_H = 350;
constexpr int SCREEN_W = 410;
constexpr int BALL_D = 54;
constexpr int BALL_R = BALL_D / 2;

uni_scene::Scene *scene;
uni_scene::Node ball;
uni_scene::Node state_label;
bool built;
bool imu_ok;
float ball_x;
float ball_y;
float ball_vx;
float ball_vy;
float base_ax;
float base_ay;
bool have_base;
int drawn_x;
int drawn_y;
uint32_t last_us;

int round_i(float value)
{
    return (int)lroundf(value);
}

void place_ball(bool force)
{
    if (!scene) {
        return;
    }
    const int x = round_i(ball_x) - BALL_R;
    const int y = round_i(ball_y) - BALL_R;
    if (!force && x == drawn_x && y == drawn_y) {
        return;
    }
    if (drawn_y >= 0) {
        const int y0 = (drawn_y < y ? drawn_y : y) - 2;
        const int y1 = (drawn_y > y ? drawn_y : y) + BALL_D + 1;
        uni_app_request_damage(0, y0, SCREEN_W - 1, y1);
    }
    drawn_x = x;
    drawn_y = y;
    scene->set_rect(ball, {x, y, BALL_D, BALL_D});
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
    scene->set_rect(title, {18, 20, 374, 44});
    scene->set_text(title, "IMU BALL");
    scene->set_font(title, &uni_font_cyr36);
    scene->set_text_color(title, UI_COLOR_GREEN);
    scene->set_text_align(title, uni_scene::TextAlign::Center);

    uni_scene::Node surface = scene->create(root, uni_scene::Kind::Panel);
    scene->set_rect(surface, {SURFACE_X, SURFACE_Y, SURFACE_W, SURFACE_H});
    scene->set_radius(surface, 20);
    scene->set_color(surface, UI_COLOR_BAR);
    scene->set_border(surface, 2, UI_COLOR_DIM);

    ball = scene->create(root, uni_scene::Kind::Panel);
    scene->set_radius(ball, BALL_R);
    scene->set_color(ball, UI_COLOR_ORANGE);

    state_label = scene->create(root, uni_scene::Kind::Label);
    scene->set_rect(state_label, {18, 454, 374, 36});
    scene->set_text(state_label, "TILT TO ROLL");
    scene->set_font(state_label, &uni_font_cyr24);
    scene->set_text_color(state_label, UI_COLOR_DIM);
    scene->set_text_align(state_label, uni_scene::TextAlign::Center);

    ball_x = SURFACE_X + SURFACE_W / 2;
    ball_y = SURFACE_Y + SURFACE_H / 2;
    ball_vx = 0.0f;
    ball_vy = 0.0f;
    base_ax = 0.0f;
    base_ay = 0.0f;
    have_base = false;
    drawn_x = -1000;
    drawn_y = -1000;
    last_us = 0;
    place_ball(true);

    built = true;
}

void update_ball(uint32_t now_us)
{
    float ax = 0.0f;
    float ay = 0.0f;
    float az = 0.0f;
    if (uni_imu_read_accel(&ax, &ay, &az) != ESP_OK) {
        return;
    }

    uint32_t dt_us = last_us ? now_us - last_us : 16000;
    last_us = now_us;
    if (dt_us == 0 || dt_us > 50000) {
        dt_us = 16000;
    }
    const float dt = (float)dt_us / 1000000.0f;

    if (!have_base) {
        base_ax = ax;
        base_ay = ay;
        have_base = true;
        last_us = now_us;
        return;
    }

    constexpr float DEADZONE_MG = 40.0f;
    constexpr float TILT_ACCEL = 1.15f;
    float tilt_x = -(ay - base_ay);
    float tilt_y = ax - base_ax;
    if (fabsf(tilt_x) < DEADZONE_MG) tilt_x = 0.0f;
    if (fabsf(tilt_y) < DEADZONE_MG) tilt_y = 0.0f;

    ball_vx += tilt_x * TILT_ACCEL * dt;
    ball_vy += tilt_y * TILT_ACCEL * dt;
    ball_vx *= expf(-1.25f * dt);
    ball_vy *= expf(-1.25f * dt);

    constexpr float MAX_SPEED = 900.0f;
    if (ball_vx > MAX_SPEED) ball_vx = MAX_SPEED;
    if (ball_vx < -MAX_SPEED) ball_vx = -MAX_SPEED;
    if (ball_vy > MAX_SPEED) ball_vy = MAX_SPEED;
    if (ball_vy < -MAX_SPEED) ball_vy = -MAX_SPEED;

    ball_x += ball_vx * dt;
    ball_y += ball_vy * dt;

    const float x0 = (float)SURFACE_X + BALL_R;
    const float x1 = (float)(SURFACE_X + SURFACE_W - BALL_R);
    const float y0 = (float)SURFACE_Y + BALL_R;
    const float y1 = (float)(SURFACE_Y + SURFACE_H - BALL_R);

    if (ball_x < x0) {
        ball_x = x0;
        ball_vx = -ball_vx * 0.55f;
    } else if (ball_x > x1) {
        ball_x = x1;
        ball_vx = -ball_vx * 0.55f;
    }
    if (ball_y < y0) {
        ball_y = y0;
        ball_vy = -ball_vy * 0.55f;
    } else if (ball_y > y1) {
        ball_y = y1;
        ball_vy = -ball_vy * 0.55f;
    }

    if (ball_vx > -1.0f && ball_vx < 1.0f) ball_vx = 0.0f;
    if (ball_vy > -1.0f && ball_vy < 1.0f) ball_vy = 0.0f;

    place_ball(false);
}

}  // namespace

void ui_imu_app_enter(ui_app_ctx_t *ctx)
{
    (void)ctx;
    build();
    imu_ok = uni_imu_acquire();
    if (scene) {
        scene->set_text(state_label, imu_ok ? "TILT TO ROLL" : "NO IMU");
        scene->set_text_color(state_label, imu_ok ? UI_COLOR_DIM : UI_COLOR_PINK);
    }
}

void ui_imu_app_exit(ui_app_ctx_t *ctx)
{
    (void)ctx;
    if (imu_ok) {
        uni_imu_release();
        imu_ok = false;
    }
    if (scene) {
        uni_scene::destroy_psram_scene(scene);
        scene = nullptr;
        built = false;
    }
}

void ui_imu_app_layout(ui_app_ctx_t *ctx)
{
    if (!scene) {
        return;
    }
    if (!ctx->snapshot) {
        if (imu_ok) {
            update_ball(ctx->now_us);
        }
        scene->update(ctx->now_us);
        if (scene->consume_redraw()) {
            uni_app_request_redraw();
        }
        if (imu_ok) {
            uni_app_request_redraw();
        }
    }
    UiBuilder &ui = *ctx->ui;
    ui.begin();
    ui.screen(ctx->theme->bg);
    scene->emit(ui);
}
