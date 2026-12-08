#pragma once

#include <stdint.h>

#include "uni_app.h"

namespace uni_scene {

enum class Kind : uint8_t {
    Panel = 0,
    Label,
    Button,
    ScrollView,
    Wheel,
    Slider,
    Switch,
    Bar,
    Arc,
    Image,
};

enum class Align : uint8_t {
    Left = 0,
    Center,
    Right,
};

enum class TextAlign : uint8_t {
    Left = 0,
    Center,
    Right,
};

enum class Layout : uint8_t {
    Absolute = 0,
    Row,
    Column,
};

enum class CrossAlign : uint8_t {
    Start = 0,
    Center,
    End,
};

enum class MainAlign : uint8_t {
    Start = 0,
    Center,
    End,
    SpaceBetween,
};

enum class TouchPhase : uint8_t {
    Down = 0,
    Move,
    Up,
    Cancel,
};

struct Rect {
    int x;
    int y;
    int w;
    int h;
};

struct Style {
    uint16_t background;
    uint16_t border_color;
    uint16_t text_color;
    int radius;
    int border_width;
};

using Node = uint32_t;
using TapCallback = bool (*)(void *user, Node node, int x, int y);
using TouchCallback = bool (*)(void *user, Node node, TouchPhase phase,
                               int x, int y, int dx, int dy);
using ValueCallback = bool (*)(void *user, Node node, int value);

enum class EventCode : uint8_t {
    Pressed = 0,
    Released,
    Clicked,
    ValueChanged,
};
using EventCallback = bool (*)(void *user, Node node, EventCode code,
                                int value, int x, int y);

class Scene {
public:
    static constexpr int MAX_NODES = 64;
    static constexpr int TEXT_SIZE = 256;

    Scene();

    Node root() const { return root_; }

    Node create(Node parent, Kind kind);
    void destroy(Node node);

    void set_rect(Node node, Rect rect);
    void set_color(Node node, uint16_t color);
    void set_opacity(Node node, uint8_t opacity);
    void set_text_color(Node node, uint16_t color);
    void set_radius(Node node, int radius);
    void set_border(Node node, int width, uint16_t color);
    void set_style(Node node, const Style &style);
    void set_text_wrap(Node node, bool wrap);
    void set_layout(Node node, Layout layout);
    void set_padding(Node node, int left, int top, int right, int bottom);
    void set_gap(Node node, int gap);
    void set_cross_align(Node node, CrossAlign align);
    void set_main_align(Node node, MainAlign align);
    void set_grow(Node node, int grow);
    void set_wrap(Node node, bool wrap);
    void set_font(Node node, const uni_font_t *font);
    void set_text(Node node, const char *text);
    void set_text_align(Node node, TextAlign align);
    void set_visible(Node node, bool visible);
    void set_clip_children(Node node, bool clip);
    void set_id(Node node, uint16_t id);
    void set_tag(Node node, uint32_t tag);
    void set_hit_enabled(Node node, bool enabled);
    void set_on_tap(Node node, TapCallback callback, void *user);
    void set_on_touch(Node node, TouchCallback callback, void *user);
    void set_wheel(Node node, const char *const *items, int count, int selected);
    void set_wheel_box(Node node, int width, int height, uint16_t color,
                       const uni_font_t *font);
    void set_wheel_step(Node node, int pixels);
    void set_wheel_gap(Node node, int pixels);
    void set_wheel_selected(Node node, int selected);
    int wheel_selected(Node node) const;
    bool wheel_busy(Node node) const;
    void set_slider(Node node, int min_value, int max_value, int value);
    void set_slider_step(Node node, int step);
    void set_slider_colors(Node node, uint16_t track, uint16_t fill,
                           uint16_t knob);
    void set_on_value(Node node, ValueCallback callback, void *user);
    void set_on_event(Node node, EventCallback callback, void *user);
    int slider_value(Node node) const;
    void set_switch(Node node, bool on);
    bool switch_on(Node node) const;
    void set_switch_colors(Node node, uint16_t track, uint16_t fill,
                           uint16_t knob);
    void set_bar(Node node, int min_value, int max_value, int value);
    int bar_value(Node node) const;
    void set_bar_colors(Node node, uint16_t track, uint16_t fill);
    void set_arc(Node node, int min_value, int max_value, int value,
                 int thickness);
    int arc_value(Node node) const;
    void set_arc_colors(Node node, uint16_t track, uint16_t fill);
    void set_image(Node node, const uint8_t *data, int stride, uint8_t format);

    Node hit_test(int x, int y) const;
    bool dispatch_tap(int x, int y);
    bool dispatch_touch(TouchPhase phase, int x, int y, int dx, int dy);
    bool consume_redraw();
    void update(uint32_t now_us);

    void emit(UiBuilder &ui);

private:
    struct NodeData {
        uint16_t generation;
        uint8_t kind;
        uint8_t text_align;
        bool used;
        bool visible;
        bool clip_children;
        bool text_wrap;
        Rect rect;
        int global_x;
        int global_y;
        int radius;
        int border;
        uint8_t layout;
        uint8_t cross_align;
        uint8_t main_align;
        bool wrap;
        int grow;
        int pad_left;
        int pad_top;
        int pad_right;
        int pad_bottom;
        int gap;
        int global_w;
        int global_h;
        uint16_t color;
        uint8_t opacity;
        uint16_t border_color;
        uint16_t text_color;
        int prev_x;
        int prev_y;
        int prev_w;
        int prev_h;
        bool prev_effective_visible;
        bool prev_valid;
        bool damage_dirty;
        uint16_t id;
        uint32_t tag;
        bool hit_enabled;
        int value_min;
        int value_max;
        int value;
        int value_step;
        int arc_thickness;
        bool switch_on;
        const uint8_t *image;
        int image_stride;
        uint8_t image_format;
        uint16_t fill_color;
        uint16_t knob_color;
        ValueCallback on_value;
        EventCallback on_event;
        int scroll_y;
        int scroll_max;
        int content_h;
        TapCallback on_tap;
        TouchCallback on_touch;
        void *event_user;
        ui_wheel_t wheel;
        ui_wheel_field_t wheel_field;
        uint32_t wheel_tag;
        int wheel_step_px;
        int wheel_gap_px;
        float wheel_velocity;
        uint32_t wheel_last_us;
        const uni_font_t *font;
        char text[TEXT_SIZE];
        int16_t parent;
        int16_t first_child;
        int16_t last_child;
        int16_t next_sibling;
    };

    NodeData nodes_[MAX_NODES];
    char wrap_lines_[16][TEXT_SIZE];
    int wrap_count_;
    Node root_;
    bool layout_dirty_;
    bool redraw_requested_;
    Node touch_capture_;
    Node scroll_capture_;
    Node scroll_inertia_;
    Node scroll_target_;
    Node wheel_capture_;
    Node wheel_inertia_;
    Node slider_capture_;
    Node switch_capture_;
    Node event_capture_;
    bool event_moved_;
    int wheel_start_y;
    float wheel_start_offset;
    int scroll_start_y;
    int scroll_start_offset;
    int scroll_last_y;
    uint32_t scroll_last_us;
    float scroll_velocity;
    bool scroll_moved;

    NodeData *resolve(Node node);
    const NodeData *resolve(Node node) const;
    Node make_handle(int index) const;
    int index_of(Node node) const;
    void mark_dirty();
    void layout_node(int index);
    void emit_node(int index, UiBuilder &ui);
    int wrap_label_text(const NodeData &node, UiBuilder &ui);
    void append_child(int parent, int child);
    void update_slider(int index, int x);
    bool is_effectively_visible(int index) const;
    void damage_prev_subtree(int index);
    Node hit_test_node(int index, int x, int y, bool clip_valid,
                       int cx0, int cy0, int cx1, int cy1) const;
    bool bubble_tap(int index, int x, int y);
    bool bubble_event(int index, EventCode code, int value, int x, int y);
    bool bubble_touch(int index, TouchPhase phase, int x, int y, int dx, int dy);
    int scroll_parent_of(int index) const;
};

Scene *create_psram_scene();
void destroy_psram_scene(Scene *scene);

class List {
public:
    static constexpr int MAX_ITEMS = 60;
    using SelectCallback = void (*)(void *user, int index);

    bool create(Scene &scene, Node parent, Rect rect,
                const char *const *items, int count, int row_h);
    void set_on_select(SelectCallback callback, void *user);
    void set_selected(int index);
    int selected() const { return selected_; }
    void set_colors(uint16_t row, uint16_t selected);
    void set_text_colors(uint16_t text, uint16_t selected_text);
    void set_font(const uni_font_t *font);
    void set_radius(int radius);
    void set_padding(int left, int top, int right, int bottom);
    void set_gap(int gap);

    Node node() const { return list_; }
    Node row_node(int index) const;
    Scene *scene() const { return scene_; }

private:
    static bool row_tap(void *user, Node node, int x, int y);
    void apply_colors();
    void apply_row_rects();

    Scene *scene_ = nullptr;
    Node list_ = 0;
    Rect rect_ = {};
    Node rows_[MAX_ITEMS] = {};
    int count_ = 0;
    int selected_ = -1;
    int row_h_ = 44;
    SelectCallback on_select_ = nullptr;
    void *select_user_ = nullptr;
    uint16_t row_color_ = UI_COLOR_BAR;
    uint16_t selected_color_ = UI_COLOR_ORANGE;
    uint16_t text_color_ = UI_COLOR_FG;
    uint16_t selected_text_color_ = UI_COLOR_FG;
    const uni_font_t *font_ = &uni_font_cyr24;
    int radius_ = 6;
    int pad_l_ = 4;
    int pad_t_ = 4;
    int pad_r_ = 4;
    int pad_b_ = 4;
    int gap_ = 4;
    int row_w_ = 0;
    int row_h_px_ = 44;
};

class Overlay {
public:
    void create(Scene &scene, Node parent, Rect panel_rect,
                uint16_t backdrop_color, uint16_t panel_color,
                uint8_t backdrop_opacity = 120);
    void set_visible(bool visible);
    void show() { set_visible(true); }
    void hide() { set_visible(false); }
    bool visible() const { return visible_; }
    void set_on_close(TapCallback callback, void *user);

    Node backdrop_node() const { return backdrop_; }
    Node panel_node() const { return panel_; }

private:
    static bool backdrop_tap(void *user, Node node, int x, int y);
    static bool panel_tap(void *user, Node node, int x, int y);

    Scene *scene_ = nullptr;
    Node backdrop_ = 0;
    Node panel_ = 0;
    bool visible_ = false;
    TapCallback on_close_ = nullptr;
    void *close_user_ = nullptr;
};

class Pager {
public:
    void configure(int page_count, int page_height);
    void reset();
    float offset() const { return offset_; }
    int page_y(int page) const;
    bool dispatch_touch(TouchPhase phase, int x, int y, int dx, int dy);
    void update(uint32_t now_us);
    bool consume_redraw();

private:
    int page_count_ = 1;
    int page_height_ = 1;
    float offset_ = 0.0f;
    float target_ = 0.0f;
    float start_offset_ = 0.0f;
    int start_y_ = 0;
    float velocity_ = 0.0f;
    uint32_t last_us_ = 0;
    bool active_ = false;
    bool dragging_ = false;
    bool redraw_ = false;
};

class Dropdown {
public:
    static constexpr int MAX_ITEMS = List::MAX_ITEMS;
    using ChangeCallback = void (*)(void *user, int index);

    bool create(Scene &scene, Node parent, Rect field, Rect list,
                const char *const *items, int count, int selected, int row_h);
    void set_on_change(ChangeCallback callback, void *user);
    void set_selected(int index);
    void select(int index, bool notify);
    int selected() const { return selected_; }

    void set_open(bool open);
    void toggle();
    void close() { set_open(false); }
    bool is_open() const { return open_; }
    void set_row_colors(uint16_t row, uint16_t selected);
    void set_field_colors(uint16_t bg, uint16_t text, uint16_t border);

    Node field_node() const { return field_; }
    Node list_node() const { return list_.node(); }
    Scene *scene() const { return scene_; }

private:
    static bool field_tap(void *user, Node node, int x, int y);
    static void list_select(void *user, int index);
    void refresh_field();

    Scene *scene_ = nullptr;
    Node field_ = 0;
    List list_;
    const char *const *items_ = nullptr;
    int count_ = 0;
    int selected_ = 0;
    bool open_ = false;
    ChangeCallback on_change_ = nullptr;
    void *change_user_ = nullptr;
};

}  // namespace uni_scene
