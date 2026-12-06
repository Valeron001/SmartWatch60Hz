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

enum class TouchPhase : uint8_t {
    Down = 0,
    Move,
    Up,
};

struct Rect {
    int x;
    int y;
    int w;
    int h;
};

using Node = uint32_t;
using TapCallback = bool (*)(void *user, Node node, int x, int y);
using TouchCallback = bool (*)(void *user, Node node, TouchPhase phase,
                               int x, int y, int dx, int dy);

class Scene {
public:
    static constexpr int MAX_NODES = 64;
    static constexpr int TEXT_SIZE = 64;

    Scene();

    Node root() const { return root_; }

    Node create(Node parent, Kind kind);
    void destroy(Node node);

    void set_rect(Node node, Rect rect);
    void set_color(Node node, uint16_t color);
    void set_text_color(Node node, uint16_t color);
    void set_radius(Node node, int radius);
    void set_border(Node node, int width, uint16_t color);
    void set_layout(Node node, Layout layout);
    void set_padding(Node node, int left, int top, int right, int bottom);
    void set_gap(Node node, int gap);
    void set_cross_align(Node node, CrossAlign align);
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
    int wheel_selected(Node node) const;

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
        Rect rect;
        int global_x;
        int global_y;
        int radius;
        int border;
        uint8_t layout;
        uint8_t cross_align;
        int pad_left;
        int pad_top;
        int pad_right;
        int pad_bottom;
        int gap;
        int global_w;
        int global_h;
        uint16_t color;
        uint16_t border_color;
        uint16_t text_color;
        uint16_t id;
        uint32_t tag;
        bool hit_enabled;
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
    Node root_;
    bool layout_dirty_;
    bool redraw_requested_;
    Node touch_capture_;
    Node scroll_capture_;
    Node scroll_inertia_;
    Node scroll_target_;
    Node wheel_capture_;
    Node wheel_inertia_;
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
    void append_child(int parent, int child);
    Node hit_test_node(int index, int x, int y, bool clip_valid,
                       int cx0, int cy0, int cx1, int cy1) const;
    bool bubble_tap(int index, int x, int y);
    bool bubble_touch(int index, TouchPhase phase, int x, int y, int dx, int dy);
    int scroll_parent_of(int index) const;
};

}  // namespace uni_scene
