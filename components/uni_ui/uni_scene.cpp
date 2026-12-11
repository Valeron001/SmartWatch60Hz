#include "uni_scene.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

namespace uni_scene {

static int wrap_index(int value, int count)
{
    if (count <= 0) return 0;
    int v = value % count;
    return v < 0 ? v + count : v;
}

static int slider_snap(int value, int min_value, int max_value, int step)
{
    if (max_value < min_value) {
        max_value = min_value;
    }
    if (value < min_value) value = min_value;
    if (value > max_value) value = max_value;
    if (step > 1) {
        value = min_value +
                ((value - min_value + step / 2) / step) * step;
        if (value > max_value) value = max_value;
    }
    return value;
}

Scene::Scene() : wrap_count_(0), root_(0), layout_dirty_(true), redraw_requested_(false), touch_capture_(0), scroll_capture_(0), scroll_inertia_(0), scroll_target_(0), wheel_capture_(0), wheel_inertia_(0), slider_capture_(0), switch_capture_(0), event_capture_(0), event_moved_(false), wheel_start_y(0), wheel_start_offset(0.0f), scroll_start_y(0), scroll_start_offset(0), scroll_last_y(0), scroll_last_us(0), scroll_velocity(0.0f), scroll_moved(false)
{
    memset(nodes_, 0, sizeof(nodes_));
    NodeData &root = nodes_[0];
    root.used = true;
    root.visible = true;
    root.generation = 1;
    root.kind = (uint8_t)Kind::Panel;
    root.text_align = (uint8_t)TextAlign::Left;
    root.color = UI_COLOR_BG;
    root.opacity = 255;
    root.text_color = UI_COLOR_FG;
    root.font = &uni_font_cyr24;
    root.parent = -1;
    root.first_child = -1;
    root.last_child = -1;
    root.next_sibling = -1;
    root.rect = Rect{0, 0, 410, 502};
    root.layout = (uint8_t)Layout::Absolute;
    root_ = make_handle(0);
}

Node Scene::make_handle(int index) const
{
    if (index < 0 || index >= MAX_NODES) {
        return 0;
    }
    return ((uint32_t)nodes_[index].generation << 16) | (uint32_t)(index + 1);
}

int Scene::index_of(Node node) const
{
    if (node == 0) {
        return -1;
    }
    const int index = (int)(node & 0xFFFFu) - 1;
    if (index < 0 || index >= MAX_NODES) {
        return -1;
    }
    return index;
}

Scene::NodeData *Scene::resolve(Node node)
{
    const int index = index_of(node);
    if (index < 0) {
        return nullptr;
    }
    NodeData &n = nodes_[index];
    if (!n.used || n.generation != (uint16_t)(node >> 16)) {
        return nullptr;
    }
    return &n;
}

const Scene::NodeData *Scene::resolve(Node node) const
{
    const int index = index_of(node);
    if (index < 0) {
        return nullptr;
    }
    const NodeData &n = nodes_[index];
    if (!n.used || n.generation != (uint16_t)(node >> 16)) {
        return nullptr;
    }
    return &n;
}

void Scene::mark_dirty()
{
    layout_dirty_ = true;
}

void Scene::append_child(int parent, int child)
{
    NodeData &p = nodes_[parent];
    NodeData &c = nodes_[child];
    c.parent = (int16_t)parent;
    c.next_sibling = -1;
    if (p.last_child < 0) {
        p.first_child = (int16_t)child;
    } else {
        nodes_[p.last_child].next_sibling = (int16_t)child;
    }
    p.last_child = (int16_t)child;
}

Node Scene::create(Node parent, Kind kind)
{
    int parent_index = index_of(parent);
    if (parent_index < 0) {
        parent_index = 0;
    }
    for (int i = 0; i < MAX_NODES; i++) {
        NodeData &n = nodes_[i];
        if (n.used) {
            continue;
        }
        const uint16_t generation = (uint16_t)(n.generation + 1);
        n = (NodeData){};
        n.used = true;
        n.visible = true;
        n.generation = generation ? generation : 1;
        n.kind = (uint8_t)kind;
        n.text_align = (uint8_t)TextAlign::Left;
        n.color = UI_COLOR_BG;
        n.opacity = 255;
        n.text_color = UI_COLOR_FG;
        n.font = &uni_font_cyr24;
        n.hit_enabled = (kind == Kind::Button) || (kind == Kind::Wheel) ||
                        (kind == Kind::Slider) || (kind == Kind::Switch);
        if (n.hit_enabled) {
            n.id = make_handle(i);
        }
        n.clip_children = (kind == Kind::ScrollView);
        if (kind == Kind::Switch) {
            n.color = UI_COLOR_BAR;
            n.fill_color = UI_COLOR_GREEN;
            n.knob_color = UI_COLOR_FG;
        }
        if (kind == Kind::Bar) {
            n.value_min = 0;
            n.value_max = 100;
            n.value = 0;
            n.fill_color = UI_COLOR_BLUE;
        }
        if (kind == Kind::Arc) {
            n.value_min = 0;
            n.value_max = 100;
            n.value = 0;
            n.arc_thickness = 12;
            n.color = UI_COLOR_BAR;
            n.fill_color = UI_COLOR_BLUE;
        }
        if (kind == Kind::Slider) {
            n.value_min = 0;
            n.value_max = 100;
            n.value = 0;
            n.fill_color = UI_COLOR_BLUE;
            n.knob_color = UI_COLOR_FG;
        }
        if (kind == Kind::Wheel) {
            n.wheel_field.scale = 1.0f;
            n.wheel_field.spacing = 0.25f;
            n.wheel_field.box_color = UI_COLOR_BLUE;
            n.wheel_field.font = &uni_font_cyr36;
            n.wheel_field.vertical = true;
            n.wheel_tag = 1;
        }
        n.parent = -1;
        n.first_child = -1;
        n.last_child = -1;
        n.next_sibling = -1;
        append_child(parent_index, i);
        mark_dirty();
        return make_handle(i);
    }
    return 0;
}

void Scene::destroy(Node node)
{
    const int index = index_of(node);
    if (index <= 0) {
        return;
    }
    NodeData &n = nodes_[index];
    if (!n.used) {
        return;
    }
    if (n.parent >= 0) {
        NodeData &p = nodes_[n.parent];
        if (p.first_child == index) {
            p.first_child = n.next_sibling;
        } else {
            int prev = p.first_child;
            while (prev >= 0 && nodes_[prev].next_sibling != index) {
                prev = nodes_[prev].next_sibling;
            }
            if (prev >= 0) {
                nodes_[prev].next_sibling = n.next_sibling;
            }
        }
        if (p.last_child == index) {
            p.last_child = -1;
            for (int i = p.first_child; i >= 0; i = nodes_[i].next_sibling) {
                p.last_child = (int16_t)i;
            }
        }
    }
    damage_prev_subtree(index);
    n.used = false;
    n.generation++;
    mark_dirty();
}

void Scene::set_rect(Node node, Rect rect)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->rect = rect;
    mark_dirty();
}

void Scene::set_color(Node node, uint16_t color)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->color = color;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_opacity(Node node, uint8_t opacity)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->opacity = opacity;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_text_color(Node node, uint16_t color)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->text_color = color;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_radius(Node node, int radius)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->radius = radius;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_border(Node node, int width, uint16_t color)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->border = width < 0 ? 0 : width;
    n->border_color = color;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_style(Node node, const Style &style)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->color = style.background;
    n->border_color = style.border_color;
    n->text_color = style.text_color;
    n->radius = style.radius;
    n->border = style.border_width;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_text_wrap(Node node, bool wrap)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->text_wrap = wrap;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_layout(Node node, Layout layout)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->layout = (uint8_t)layout;
    mark_dirty();
}

void Scene::set_padding(Node node, int left, int top, int right, int bottom)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->pad_left = left;
    n->pad_top = top;
    n->pad_right = right;
    n->pad_bottom = bottom;
    mark_dirty();
}

void Scene::set_gap(Node node, int gap)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->gap = gap;
    mark_dirty();
}

void Scene::set_cross_align(Node node, CrossAlign align)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->cross_align = (uint8_t)align;
    mark_dirty();
}

void Scene::set_main_align(Node node, MainAlign align)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->main_align = (uint8_t)align;
    mark_dirty();
}

void Scene::set_grow(Node node, int grow)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->grow = grow > 0 ? grow : 0;
    mark_dirty();
}

void Scene::set_wrap(Node node, bool wrap)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->wrap = wrap;
    mark_dirty();
}

void Scene::set_font(Node node, const uni_font_t *font)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->font = font ? font : &uni_font_cyr24;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_text(Node node, const char *text)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    snprintf(n->text, sizeof(n->text), "%s", text ? text : "");
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_text_align(Node node, TextAlign align)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->text_align = (uint8_t)align;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_visible(Node node, bool visible)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->visible = visible;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_clip_children(Node node, bool clip)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->clip_children = clip;
    mark_dirty();
}

void Scene::set_id(Node node, uint16_t id)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->id = id;
    mark_dirty();
}

void Scene::set_tag(Node node, uint32_t tag)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->tag = tag;
    mark_dirty();
}

void Scene::set_hit_enabled(Node node, bool enabled)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->hit_enabled = enabled;
}

void Scene::set_on_tap(Node node, TapCallback callback, void *user)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->on_tap = callback;
    n->event_user = user;
    if (callback) {
        n->hit_enabled = true;
    }
}

void Scene::set_wheel(Node node, const char *const *items, int count, int selected)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->wheel.items = items;
    n->wheel.count = count > 0 ? count : 0;
    n->wheel.selected = selected >= 0 && selected < n->wheel.count ? selected : 0;
    n->wheel.offset = (float)n->wheel.selected;
    n->wheel_velocity = 0.0f;
    n->wheel_last_us = 0;
    n->wheel_tag++;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_wheel_step(Node node, int pixels)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->wheel_step_px = pixels;
    n->wheel_tag++;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_wheel_gap(Node node, int pixels)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->wheel_gap_px = pixels;
    n->wheel_tag++;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_wheel_box(Node node, int width, int height, uint16_t color,
                          const uni_font_t *font)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->wheel_field.box_w = width;
    n->wheel_field.box_h = height;
    n->wheel_field.box_color = color;
    n->wheel_field.font = font ? font : &uni_font_cyr36;
    n->wheel_tag++;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_wheel_selected(Node node, int selected)
{
    NodeData *n = resolve(node);
    if (!n || n->wheel.count <= 0) {
        return;
    }
    selected = wrap_index(selected, n->wheel.count);
    n->wheel.selected = selected;
    n->wheel.offset = (float)selected;
    n->wheel_velocity = 0.0f;
    n->wheel_tag++;
    n->damage_dirty = true;
    mark_dirty();
}

int Scene::wheel_selected(Node node) const
{
    const NodeData *n = resolve(node);
    return n ? n->wheel.selected : 0;
}

void Scene::set_slider(Node node, int min_value, int max_value, int value)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    if (max_value < min_value) {
        max_value = min_value;
    }
    n->value_min = min_value;
    n->value_max = max_value;
    n->value = slider_snap(value, min_value, max_value, n->value_step);
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_slider_step(Node node, int step)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->value_step = step > 0 ? step : 0;
    const int value = slider_snap(n->value, n->value_min, n->value_max,
                                  n->value_step);
    if (value != n->value) {
        n->value = value;
        n->damage_dirty = true;
        mark_dirty();
    }
}

void Scene::set_slider_colors(Node node, uint16_t track, uint16_t fill,
                              uint16_t knob)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->color = track;
    n->fill_color = fill;
    n->knob_color = knob;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_on_value(Node node, ValueCallback callback, void *user)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->on_value = callback;
    n->event_user = user;
    if (callback) {
        n->hit_enabled = true;
    }
}

void Scene::set_on_event(Node node, EventCallback callback, void *user)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->on_event = callback;
    n->event_user = user;
    if (callback) {
        n->hit_enabled = true;
    }
}

int Scene::slider_value(Node node) const
{
    const NodeData *n = resolve(node);
    return n ? n->value : 0;
}

void Scene::set_switch(Node node, bool on)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->switch_on = on;
    n->value = on ? 1 : 0;
    n->damage_dirty = true;
    mark_dirty();
}

bool Scene::switch_on(Node node) const
{
    const NodeData *n = resolve(node);
    return n ? n->switch_on : false;
}

void Scene::set_switch_colors(Node node, uint16_t track, uint16_t fill,
                              uint16_t knob)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->color = track;
    n->fill_color = fill;
    n->knob_color = knob;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_bar(Node node, int min_value, int max_value, int value)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    if (max_value < min_value) {
        max_value = min_value;
    }
    n->value_min = min_value;
    n->value_max = max_value;
    if (value < min_value) value = min_value;
    if (value > max_value) value = max_value;
    n->value = value;
    n->damage_dirty = true;
    mark_dirty();
}

int Scene::bar_value(Node node) const
{
    const NodeData *n = resolve(node);
    return n ? n->value : 0;
}

void Scene::set_arc(Node node, int min_value, int max_value, int value,
                    int thickness)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    if (max_value < min_value) {
        max_value = min_value;
    }
    n->value_min = min_value;
    n->value_max = max_value;
    if (value < min_value) value = min_value;
    if (value > max_value) value = max_value;
    n->value = value;
    n->arc_thickness = thickness > 0 ? thickness : 1;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_image(Node node, const uint8_t *data, int stride,
                      uint8_t format)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->image = data;
    n->image_stride = stride;
    n->image_format = format;
    n->damage_dirty = true;
    mark_dirty();
}

int Scene::arc_value(Node node) const
{
    const NodeData *n = resolve(node);
    return n ? n->value : 0;
}

void Scene::set_arc_colors(Node node, uint16_t track, uint16_t fill)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->color = track;
    n->fill_color = fill;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::set_bar_colors(Node node, uint16_t track, uint16_t fill)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->color = track;
    n->fill_color = fill;
    n->damage_dirty = true;
    mark_dirty();
}

void Scene::update_slider(int index, int x)
{
    NodeData &n = nodes_[index];
    if (n.value_max <= n.value_min) {
        return;
    }
    int left = n.global_x;
    int width = n.global_w;
    if (width <= 0) {
        return;
    }
    int next = n.value_min +
               (x - left) * (n.value_max - n.value_min) / width;
    next = slider_snap(next, n.value_min, n.value_max, n.value_step);
    if (next == n.value) {
        return;
    }
    n.value = next;
    n.damage_dirty = true;
    mark_dirty();
    redraw_requested_ = true;
    if (n.on_value) {
        n.on_value(n.event_user, make_handle(index), next);
    }
    bubble_event(index, EventCode::ValueChanged, next, x, n.global_y);
}

bool Scene::wheel_busy(Node node) const
{
    const NodeData *n = resolve(node);
    if (!n) {
        return false;
    }
    return wheel_capture_ == node || wheel_inertia_ == node ||
           fabsf(n->wheel.offset - (float)n->wheel.selected) > 0.02f;
}

void Scene::set_on_touch(Node node, TouchCallback callback, void *user)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->on_touch = callback;
    n->event_user = user;
    if (callback) {
        n->hit_enabled = true;
    }
}

Node Scene::hit_test_node(int index, int x, int y, bool clip_valid,
                          int cx0, int cy0, int cx1, int cy1) const
{
    const NodeData &n = nodes_[index];
    if (!n.used || !n.visible) {
        return 0;
    }

    bool child_clip = clip_valid;
    int ccx0 = cx0, ccy0 = cy0, ccx1 = cx1, ccy1 = cy1;
    if (n.clip_children) {
        const int bw = n.border > 0 ? n.border : 0;
        child_clip = true;
        int nx0 = n.global_x + bw;
        int ny0 = n.global_y + bw;
        int nx1 = n.global_x + n.global_w - bw - 1;
        int ny1 = n.global_y + n.global_h - bw - 1;
        if (clip_valid) {
            if (nx0 < cx0) nx0 = cx0;
            if (ny0 < cy0) ny0 = cy0;
            if (nx1 > cx1) nx1 = cx1;
            if (ny1 > cy1) ny1 = cy1;
        }
        ccx0 = nx0; ccy0 = ny0; ccx1 = nx1; ccy1 = ny1;
    }

    int children[MAX_NODES];
    int child_count = 0;
    for (int child = n.first_child; child >= 0 && child_count < MAX_NODES;
         child = nodes_[child].next_sibling) {
        children[child_count++] = child;
    }
    for (int i = child_count - 1; i >= 0; i--) {
        Node hit = hit_test_node(children[i], x, y, child_clip, ccx0, ccy0, ccx1, ccy1);
        if (hit) {
            return hit;
        }
    }

    if (n.hit_enabled && x >= n.global_x && x < n.global_x + n.global_w &&
        y >= n.global_y && y < n.global_y + n.global_h) {
        if (!clip_valid || (x >= cx0 && x <= cx1 && y >= cy0 && y <= cy1)) {
            return make_handle(index);
        }
    }
    return 0;
}

Node Scene::hit_test(int x, int y) const
{
    int children[MAX_NODES];
    int child_count = 0;
    for (int child = nodes_[0].first_child; child >= 0 && child_count < MAX_NODES;
         child = nodes_[child].next_sibling) {
        children[child_count++] = child;
    }
    for (int i = child_count - 1; i >= 0; i--) {
        Node hit = hit_test_node(children[i], x, y, false, 0, 0, 409, 501);
        if (hit) {
            return hit;
        }
    }
    return 0;
}

bool Scene::bubble_tap(int index, int x, int y)
{
    while (index >= 0) {
        NodeData &n = nodes_[index];
        if (n.on_tap && n.on_tap(n.event_user, make_handle(index), x, y)) {
            return true;
        }
        index = n.parent;
    }
    return false;
}

bool Scene::bubble_event(int index, EventCode code, int value, int x, int y)
{
    while (index >= 0) {
        NodeData &n = nodes_[index];
        if (n.on_event &&
            n.on_event(n.event_user, make_handle(index), code, value, x, y)) {
            return true;
        }
        index = n.parent;
    }
    return false;
}

bool Scene::dispatch_tap(int x, int y)
{
    const Node hit = hit_test(x, y);
    if (!hit) {
        return false;
    }
    const int index = index_of(hit);
    if (bubble_event(index, EventCode::Clicked, 0, x, y)) {
        return true;
    }
    return bubble_tap(index, x, y);
}

bool Scene::bubble_touch(int index, TouchPhase phase, int x, int y, int dx, int dy)
{
    while (index >= 0) {
        NodeData &n = nodes_[index];
        if (n.on_touch && n.on_touch(n.event_user, make_handle(index), phase, x, y, dx, dy)) {
            return true;
        }
        index = n.parent;
    }
    return false;
}

int Scene::scroll_parent_of(int index) const
{
    while (index >= 0) {
        const NodeData &n = nodes_[index];
        if ((Kind)n.kind == Kind::ScrollView && n.scroll_max > 0) {
            return index;
        }
        index = n.parent;
    }
    return -1;
}

bool Scene::consume_redraw()
{
    const bool r = redraw_requested_;
    redraw_requested_ = false;
    return r;
}

bool Scene::dispatch_touch(TouchPhase phase, int x, int y, int dx, int dy)
{
    if (phase == TouchPhase::Cancel) {
        const bool handled = touch_capture_ || scroll_capture_ || wheel_capture_ ||
                             slider_capture_ || switch_capture_ || event_capture_;
        if (touch_capture_) {
            bubble_touch(index_of(touch_capture_), phase, x, y, dx, dy);
        }
        touch_capture_ = 0;
        scroll_capture_ = 0;
        scroll_inertia_ = 0;
        scroll_target_ = 0;
        wheel_capture_ = 0;
        wheel_inertia_ = 0;
        slider_capture_ = 0;
        switch_capture_ = 0;
        event_capture_ = 0;
        event_moved_ = false;
        scroll_moved = false;
        scroll_velocity = 0.0f;
        return handled;
    }
    if (phase == TouchPhase::Down) {
        touch_capture_ = 0;
        wheel_capture_ = 0;
        slider_capture_ = 0;
        switch_capture_ = 0;
        event_capture_ = 0;
        event_moved_ = false;
        scroll_capture_ = 0;
        scroll_inertia_ = 0;
        scroll_velocity = 0.0f;
        scroll_moved = false;
        const Node hit = hit_test(x, y);
        if (!hit) {
            return false;
        }
        if (bubble_touch(index_of(hit), phase, x, y, dx, dy)) {
            touch_capture_ = hit;
            return true;
        }
        const int hit_index = index_of(hit);
        if (hit_index >= 0 && (Kind)nodes_[hit_index].kind == Kind::Switch) {
            NodeData &sw = nodes_[hit_index];
            switch_capture_ = hit;
            sw.switch_on = !sw.switch_on;
            sw.value = sw.switch_on ? 1 : 0;
            sw.damage_dirty = true;
            mark_dirty();
            redraw_requested_ = true;
            if (sw.on_value) {
                sw.on_value(sw.event_user, make_handle(hit_index), sw.value);
            }
            bubble_event(hit_index, EventCode::ValueChanged, sw.value, x, y);
            bubble_event(hit_index, EventCode::Pressed, sw.value, x, y);
            return true;
        }
        if (hit_index >= 0 && nodes_[hit_index].on_event) {
            event_capture_ = hit;
            event_moved_ = false;
            bubble_event(hit_index, EventCode::Pressed, 0, x, y);
            return true;
        }
        if (hit_index >= 0 && (Kind)nodes_[hit_index].kind == Kind::Slider) {
            slider_capture_ = hit;
            update_slider(hit_index, x);
            return true;
        }
        if (hit_index >= 0 && (Kind)nodes_[hit_index].kind == Kind::Wheel &&
            nodes_[hit_index].wheel.count > 0) {
            wheel_capture_ = hit;
            wheel_inertia_ = 0;
            wheel_start_y = y;
            wheel_start_offset = nodes_[hit_index].wheel.offset;
            nodes_[hit_index].wheel_velocity = 0.0f;
            nodes_[hit_index].wheel_last_us = (uint32_t)esp_timer_get_time();
            return true;
        }
        const int si = scroll_parent_of(hit_index);
        if (si >= 0) {
            scroll_capture_ = make_handle(si);
            scroll_target_ = hit;
            scroll_start_y = y;
            scroll_last_y = y;
            scroll_last_us = (uint32_t)esp_timer_get_time();
            scroll_start_offset = nodes_[si].scroll_y;
            return true;
        }
        return false;
    }

    if (event_capture_) {
        if (phase == TouchPhase::Move) {
            if (dx > 12 || dx < -12 || dy > 12 || dy < -12) {
                event_moved_ = true;
            }
            return true;
        }
        if (phase == TouchPhase::Up) {
            const Node captured = event_capture_;
            const bool clicked = !event_moved_;
            event_capture_ = 0;
            event_moved_ = false;
            bubble_event(index_of(captured), EventCode::Released, 0, x, y);
            if (clicked) {
                bubble_event(index_of(captured), EventCode::Clicked, 0, x, y);
            }
            return true;
        }
        return true;
    }

    if (switch_capture_) {
        if (phase == TouchPhase::Up) {
            switch_capture_ = 0;
        }
        return true;
    }

    if (slider_capture_) {
        const int si = index_of(slider_capture_);
        if (si < 0 || !nodes_[si].used) {
            slider_capture_ = 0;
            return false;
        }
        update_slider(si, x);
        if (phase == TouchPhase::Up) {
            slider_capture_ = 0;
        }
        return true;
    }

    if (wheel_capture_) {
        const int wi = index_of(wheel_capture_);
        if (wi < 0 || !nodes_[wi].used) {
            wheel_capture_ = 0;
            return false;
        }
        NodeData &w = nodes_[wi];
        if (phase == TouchPhase::Move) {
            float step = (float)w.wheel_step_px;
            if (step <= 0.0f) {
                step = (float)uni_wheel_default_style()->drag_step_px;
            }
            if (step < 8.0f) step = 8.0f;
            const uint32_t now = (uint32_t)esp_timer_get_time();
            const uint32_t dt_us = now - w.wheel_last_us;
            const float next = wheel_start_offset - (float)(y - wheel_start_y) / step;
            const float diff = next - w.wheel.offset;
            if (dt_us > 1000 && dt_us < 100000) {
                const float inst = diff * 1000000.0f / (float)dt_us;
                w.wheel_velocity = w.wheel_velocity * 0.55f + inst * 0.45f;
            }
            w.wheel.offset = next;
            w.wheel.selected = wrap_index((int)roundf(next), w.wheel.count);
            w.wheel_last_us = now;
            w.wheel_tag++;
            w.damage_dirty = true;
            mark_dirty();
            redraw_requested_ = true;
            return true;
        }
        if (phase == TouchPhase::Up) {
            w.wheel.selected = wrap_index((int)roundf(w.wheel.offset), w.wheel.count);
            w.wheel_tag++;
            w.damage_dirty = true;
            if (fabsf(w.wheel_velocity) < 1.0f) {
                w.wheel.offset = (float)w.wheel.selected;
                w.wheel_velocity = 0.0f;
            } else {
                wheel_inertia_ = wheel_capture_;
            }
            wheel_capture_ = 0;
            mark_dirty();
            redraw_requested_ = true;
            return true;
        }
        return false;
    }

    if (scroll_capture_) {
        const int si = index_of(scroll_capture_);
        if (si < 0 || !nodes_[si].used) {
            scroll_capture_ = 0;
            return false;
        }
        NodeData &sv = nodes_[si];
        if (phase == TouchPhase::Move) {
            const uint32_t now = (uint32_t)esp_timer_get_time();
            const int delta = y - scroll_start_y;
            if (delta > 4 || delta < -4) {
                scroll_moved = true;
            }
            int next = scroll_start_offset - delta;
            if (next < 0) next = 0;
            if (next > sv.scroll_max) next = sv.scroll_max;
            if (next != sv.scroll_y) {
                sv.scroll_y = next;
                mark_dirty();
                redraw_requested_ = true;
            }
            const uint32_t dt_us = now - scroll_last_us;
            if (dt_us > 1000 && dt_us < 100000) {
                scroll_velocity = -(float)(y - scroll_last_y) * 1000000.0f / (float)dt_us;
            }
            scroll_last_us = now;
            scroll_last_y = y;
            return true;
        }
        if (phase == TouchPhase::Up) {
            const Node target = scroll_target_;
            const bool moved = scroll_moved;
            const Node inertia = scroll_capture_;
            scroll_capture_ = 0;
            scroll_target_ = 0;
            if (!moved && target) {
                bubble_tap(index_of(target), x, y);
            } else if (fabsf(scroll_velocity) < 30.0f) {
                scroll_velocity = 0.0f;
            } else {
                scroll_inertia_ = inertia;
                redraw_requested_ = true;
            }
            return true;
        }
        return false;
    }

    if (!touch_capture_) {
        return false;
    }
    const int index = index_of(touch_capture_);
    if (index < 0 || !nodes_[index].used) {
        touch_capture_ = 0;
        return false;
    }
    const bool handled = bubble_touch(index, phase, x, y, dx, dy);
    if (phase == TouchPhase::Up) {
        touch_capture_ = 0;
    }
    return handled;
}

void Scene::update(uint32_t now_us)
{
    if (wheel_inertia_ && !wheel_capture_) {
        const int wi = index_of(wheel_inertia_);
        if (wi < 0 || !nodes_[wi].used) {
            wheel_inertia_ = 0;
        } else {
            NodeData &w = nodes_[wi];
            uint32_t dt_us = now_us - w.wheel_last_us;
            w.wheel_last_us = now_us;
            if (dt_us == 0 || dt_us > 50000) dt_us = 16000;
            const float dt = (float)dt_us / 1000000.0f;
            w.wheel.offset += w.wheel_velocity * dt;
            w.wheel_velocity *= expf(-3.8f * dt);
            w.wheel.selected = wrap_index((int)roundf(w.wheel.offset), w.wheel.count);
            w.wheel_tag++;
            w.damage_dirty = true;
            mark_dirty();
            redraw_requested_ = true;
            if (fabsf(w.wheel_velocity) < 0.8f) {
                w.wheel.offset = (float)w.wheel.selected;
                w.wheel_velocity = 0.0f;
                wheel_inertia_ = 0;
            }
        }
        return;
    }
    if (wheel_capture_) {
        return;
    }
    if (scroll_capture_ || !scroll_inertia_ || fabsf(scroll_velocity) < 1.0f) {
        scroll_last_us = now_us;
        return;
    }
    const int si = index_of(scroll_inertia_);
    if (si < 0 || !nodes_[si].used) {
        scroll_inertia_ = 0;
        scroll_velocity = 0.0f;
        return;
    }
    uint32_t dt_us = now_us - scroll_last_us;
    scroll_last_us = now_us;
    if (dt_us == 0 || dt_us > 50000) dt_us = 16000;
    const float dt = (float)dt_us / 1000000.0f;
    NodeData &sv = nodes_[si];
    float next = (float)sv.scroll_y + scroll_velocity * dt;
    if (next < 0.0f) {
        next = 0.0f;
        scroll_velocity = 0.0f;
    } else if (next > (float)sv.scroll_max) {
        next = (float)sv.scroll_max;
        scroll_velocity = 0.0f;
    } else {
        scroll_velocity *= expf(-4.5f * dt);
    }
    const int nv = (int)next;
    if (nv != sv.scroll_y) {
        sv.scroll_y = nv;
        mark_dirty();
        redraw_requested_ = true;
    }
    if (fabsf(scroll_velocity) < 8.0f) {
        scroll_velocity = 0.0f;
        scroll_inertia_ = 0;
    }
}

void Scene::layout_node(int index)
{
    NodeData &n = nodes_[index];
    if (index == 0) {
        n.global_x = n.rect.x;
        n.global_y = n.rect.y;
        n.global_w = n.rect.w;
        n.global_h = n.rect.h;
    }

    const int bw = n.border > 0 ? n.border : 0;
    const int content_x = n.global_x + bw + n.pad_left;
    const int content_y = n.global_y + bw + n.pad_top;
    const int content_w = n.global_w - bw * 2 - n.pad_left - n.pad_right;
    const int content_h = n.global_h - bw * 2 - n.pad_top - n.pad_bottom;

    if ((Kind)n.kind == Kind::ScrollView) {
        int total = bw * 2 + n.pad_top + n.pad_bottom;
        int count = 0;
        for (int child = n.first_child; child >= 0; child = nodes_[child].next_sibling) {
            total += nodes_[child].rect.h;
            if (count > 0) total += n.gap;
            count++;
        }
        n.content_h = total;
        n.scroll_max = total > n.global_h ? total - n.global_h : 0;
        if (n.scroll_y > n.scroll_max) n.scroll_y = n.scroll_max;
        if (n.scroll_y < 0) n.scroll_y = 0;

        int cursor = 0;
        const int sy = content_y - n.scroll_y;
        for (int child = n.first_child; child >= 0; child = nodes_[child].next_sibling) {
            NodeData &c = nodes_[child];
            int offset = 0;
            if (c.rect.w < content_w) {
                if ((CrossAlign)n.cross_align == CrossAlign::Center) {
                    offset = (content_w - c.rect.w) / 2;
                } else if ((CrossAlign)n.cross_align == CrossAlign::End) {
                    offset = content_w - c.rect.w;
                }
            }
            c.global_x = content_x + offset;
            c.global_y = sy + cursor;
            c.global_w = c.rect.w;
            c.global_h = c.rect.h;
            layout_node(child);
            cursor += c.rect.h + n.gap;
        }
        return;
    }

    int children[MAX_NODES];
    int child_count = 0;
    for (int child = n.first_child; child >= 0 && child_count < MAX_NODES;
         child = nodes_[child].next_sibling) {
        children[child_count++] = child;
    }

    if (child_count == 0) {
        return;
    }

    const bool row = (Layout)n.layout == Layout::Row;
    const bool column = (Layout)n.layout == Layout::Column;
    if (!row && !column) {
        for (int i = 0; i < child_count; i++) {
            NodeData &c = nodes_[children[i]];
            c.global_x = n.global_x + c.rect.x;
            c.global_y = n.global_y + c.rect.y;
            c.global_w = c.rect.w;
            c.global_h = c.rect.h;
            layout_node(children[i]);
        }
        return;
    }

    int main_sizes[MAX_NODES];
    int cross_sizes[MAX_NODES];
    int total_main = 0;
    int total_grow = 0;
    for (int i = 0; i < child_count; i++) {
        const NodeData &c = nodes_[children[i]];
        main_sizes[i] = row ? c.rect.w : c.rect.h;
        cross_sizes[i] = row ? c.rect.h : c.rect.w;
        total_main += main_sizes[i];
        total_grow += c.grow;
    }
    total_main += n.gap * (child_count - 1);

    const int available_main = row ? content_w : content_h;
    if (total_grow > 0) {
        int extra = available_main - total_main;
        if (extra < 0) extra = 0;
        int used = 0;
        for (int i = 0; i < child_count; i++) {
            const int grow = nodes_[children[i]].grow;
            if (grow <= 0) continue;
            const int add = (i == child_count - 1) ? extra - used
                                                   : extra * grow / total_grow;
            main_sizes[i] += add;
            used += add;
            total_main += add;
        }
    }

    int cursor = 0;
    int line_cross = 0;
    int line_cursor = 0;
    int gap = n.gap;
    if ((MainAlign)n.main_align == MainAlign::Center) {
        cursor = (available_main - total_main) / 2;
    } else if ((MainAlign)n.main_align == MainAlign::End) {
        cursor = available_main - total_main;
    } else if ((MainAlign)n.main_align == MainAlign::SpaceBetween) {
        if (child_count > 1) {
            const int child_total = total_main - n.gap * (child_count - 1);
            gap = (available_main - child_total) / (child_count - 1);
            if (gap < 0) gap = 0;
        }
        cursor = 0;
    }
    if (cursor < 0) cursor = 0;

    for (int i = 0; i < child_count; i++) {
        NodeData &c = nodes_[children[i]];
        if (n.wrap && row && cursor > 0 &&
            cursor + main_sizes[i] > available_main) {
            line_cursor += line_cross + n.gap;
            cursor = 0;
            line_cross = 0;
        }

        int cross_offset = 0;
        const int cross_available = row ? content_h : content_w;
        if (cross_sizes[i] < cross_available) {
            if ((CrossAlign)n.cross_align == CrossAlign::Center) {
                cross_offset = (cross_available - cross_sizes[i]) / 2;
            } else if ((CrossAlign)n.cross_align == CrossAlign::End) {
                cross_offset = cross_available - cross_sizes[i];
            }
        }

        if (row) {
            c.global_x = content_x + cursor;
            c.global_y = content_y + line_cursor + cross_offset;
            c.global_w = main_sizes[i];
            c.global_h = cross_sizes[i];
            cursor += main_sizes[i] + gap;
            if (cross_sizes[i] > line_cross) line_cross = cross_sizes[i];
        } else {
            c.global_x = content_x + cross_offset;
            c.global_y = content_y + cursor;
            c.global_w = cross_sizes[i];
            c.global_h = main_sizes[i];
            cursor += main_sizes[i] + gap;
        }
        layout_node(children[i]);
    }
}

int Scene::wrap_label_text(const NodeData &node, UiBuilder &ui)
{
    const uni_font_t *font = node.font ? node.font : &uni_font_cyr24;
    const int max_w = node.global_w > 0 ? node.global_w : 320;
    int count = 0;
    const char *p = node.text;
    while (*p && count < 16 && wrap_count_ < 16) {
        while (*p == '\n') {
            p++;
        }
        if (!*p) {
            break;
        }
        char *line = wrap_lines_[wrap_count_];
        size_t len = 0;
        line[0] = '\0';
        bool has_word = false;

        while (*p && *p != '\n') {
            while (*p == ' ' || *p == '\t') {
                p++;
            }
            if (!*p || *p == '\n') {
                break;
            }
            const char *word = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
                p++;
            }
            size_t word_len = (size_t)(p - word);

            char candidate[TEXT_SIZE];
            size_t candidate_len = 0;
            if (len > 0) {
                memcpy(candidate, line, len);
                candidate_len = len;
                candidate[candidate_len++] = ' ';
            }
            if (candidate_len + word_len >= sizeof(candidate)) {
                word_len = sizeof(candidate) - candidate_len - 1;
            }
            memcpy(candidate + candidate_len, word, word_len);
            candidate[candidate_len + word_len] = '\0';

            if (has_word && ui.font_width(font, candidate) > max_w) {
                p = word;
                break;
            }
            if (len > 0) {
                line[len++] = ' ';
            }
            if (len + word_len >= TEXT_SIZE) {
                word_len = TEXT_SIZE - len - 1;
            }
            memcpy(line + len, word, word_len);
            len += word_len;
            line[len] = '\0';
            has_word = true;
        }

        if (has_word) {
            wrap_count_++;
            count++;
        }
        if (*p == '\n') {
            p++;
        }
        if (!has_word) {
            break;
        }
    }
    return count;
}

void Scene::emit_node(int index, UiBuilder &ui)
{
    NodeData &n = nodes_[index];
    if (!n.visible) {
        return;
    }
    const int x = n.global_x;
    const int y = n.global_y;
    const int w = n.global_w;
    const int h = n.global_h;

    const int bw = n.border > 0 ? n.border : 0;
    switch ((Kind)n.kind) {
    case Kind::Panel:
    case Kind::ScrollView:
        if (bw > 0) {
            ui.rrect(x, y, w, h, n.radius, n.border_color);
            if (n.opacity < 255) {
                ui.rrect_alpha(x + bw, y + bw, w - bw * 2, h - bw * 2,
                               n.radius > bw ? n.radius - bw : 0, n.color,
                               n.opacity);
            } else {
                ui.rrect(x + bw, y + bw, w - bw * 2, h - bw * 2,
                         n.radius > bw ? n.radius - bw : 0, n.color);
            }
        } else if (n.id) {
            ui.panel(n.id, x, y, w, h, n.radius, n.color, n.tag);
        } else if (n.opacity < 255) {
            ui.rrect_alpha(x, y, w, h, n.radius, n.color, n.opacity);
        } else {
            ui.rrect(x, y, w, h, n.radius, n.color);
        }
        break;
    case Kind::Wheel: {
        n.wheel_field.x = x;
        n.wheel_field.y = y - 5;
        n.wheel_field.w = w + 20;
        n.wheel_field.h = h + 12;
        n.wheel_field.wheel_w = w;
        n.wheel_field.wheel_h = h;
        const int gap_px = n.wheel_gap_px > 0 ? n.wheel_gap_px
                                               : uni_wheel_default_style()->gap_px;
        if (gap_px > 0 && h > 0) {
            n.wheel_field.spacing = (float)gap_px / (float)h;
        }
        n.wheel_field.label = nullptr;
        n.wheel_field.wheel = &n.wheel;
        n.wheel_field.frame_w = n.border;
        n.wheel_field.frame_color = n.border_color;
        if (n.wheel_field.box_w <= 0) n.wheel_field.box_w = w - 20;
        if (n.wheel_field.box_h <= 0) n.wheel_field.box_h = h / 3;
        ui.wheel_field(n.id, &n.wheel_field, n.wheel_tag);
        break;
    }
    case Kind::Slider: {
        const int track_h = 8;
        const int track_y = y + (h - track_h) / 2;
        const int radius = track_h / 2;
        const int range = n.value_max - n.value_min;
        int fill_w = range > 0 ? w * (n.value - n.value_min) / range : 0;
        ui.rrect(x, track_y, w, track_h, radius, n.color);
        if (fill_w > 0) {
            ui.rrect(x, track_y, fill_w, track_h, radius, n.fill_color);
        }
        int knob_r = h / 2 - 6;
        if (knob_r < 8) knob_r = 8;
        if (knob_r > 14) knob_r = 14;
        int knob_x = x + fill_w;
        if (knob_x < x + knob_r) knob_x = x + knob_r;
        if (knob_x > x + w - knob_r) knob_x = x + w - knob_r;
        ui.circle(knob_x, y + h / 2, knob_r, n.knob_color);
        break;
    }
    case Kind::Switch: {
        const int h2 = n.global_h;
        const int radius = h2 / 2;
        const int knob_r = radius > 4 ? radius - 4 : 1;
        ui.rrect(x, y, w, h2, radius, n.color);
        if (n.switch_on) {
            ui.rrect(x, y, w, h2, radius, n.fill_color);
            ui.circle(x + w - radius, y + radius, knob_r, n.knob_color);
        } else {
            ui.circle(x + radius, y + radius, knob_r, n.knob_color);
        }
        break;
    }
    case Kind::Bar: {
        const int range = n.value_max - n.value_min;
        const int track_h = 10;
        const int track_y = y + (h - track_h) / 2;
        const int fill_w = range > 0 ? w * (n.value - n.value_min) / range : 0;
        ui.rrect(x, track_y, w, track_h, track_h / 2, n.color);
        if (fill_w > 0) {
            ui.rrect(x, track_y, fill_w, track_h, track_h / 2, n.fill_color);
        }
        break;
    }
    case Kind::Arc: {
        const int range = n.value_max - n.value_min;
        const int percent = range > 0
                                ? (n.value - n.value_min) * 100 / range
                                : 0;
        ui.arc(x, y, w, h, n.arc_thickness, n.color, n.fill_color, percent);
        break;
    }
    case Kind::Image:
        if (n.image) {
            ui.image(x, y, w, h, n.image, n.image_stride, n.image_format);
        }
        break;
    case Kind::Label: {
        const uni_font_t *font = n.font ? n.font : &uni_font_cyr24;
        int clip_y0 = y + bw;
        int clip_y1 = y + h - bw - 1;
        if (!n.text_wrap) {
            const int text_y = y + (h - font->line_height) / 2;
            if (text_y < clip_y0) clip_y0 = text_y;
            if (text_y + font->line_height - 1 > clip_y1) {
                clip_y1 = text_y + font->line_height - 1;
            }
        }
        ui.push_clip(x + bw, clip_y0, x + w - bw - 1, clip_y1);
        if (n.text_wrap) {
            const int first = wrap_count_;
            const int count = wrap_label_text(n, ui);
            int ty = y;
            for (int i = 0; i < count; i++) {
                const char *line = wrap_lines_[first + i];
                const int tw = ui.font_width(font, line);
                int tx = x;
                if ((TextAlign)n.text_align == TextAlign::Center) {
                    tx = x + (w - tw) / 2;
                } else if ((TextAlign)n.text_align == TextAlign::Right) {
                    tx = x + w - tw;
                }
                ui.font(font, tx, ty, n.text_color, line);
                ty += font->line_height + 4;
            }
        } else {
            const int tw = ui.font_width(font, n.text);
            int tx = x;
            if ((TextAlign)n.text_align == TextAlign::Center) {
                tx = x + (w - tw) / 2;
            } else if ((TextAlign)n.text_align == TextAlign::Right) {
                tx = x + w - tw;
            }
            const int ty = y + (h - font->line_height) / 2;
            ui.font(font, tx, ty, n.text_color, n.text);
        }
        ui.pop_clip();
        break;
    }
    case Kind::Button: {
        const uni_font_t *font = n.font ? n.font : &uni_font_cyr24;
        if (bw > 0) {
            ui.rrect(x, y, w, h, n.radius, n.border_color);
            if (n.opacity < 255) {
                ui.rrect_alpha(x + bw, y + bw, w - bw * 2, h - bw * 2,
                               n.radius > bw ? n.radius - bw : 0, n.color,
                               n.opacity);
            } else {
                ui.rrect(x + bw, y + bw, w - bw * 2, h - bw * 2,
                         n.radius > bw ? n.radius - bw : 0, n.color);
            }
        } else if (n.id) {
            ui.panel(n.id, x, y, w, h, n.radius, n.color, n.tag);
        } else if (n.opacity < 255) {
            ui.rrect_alpha(x, y, w, h, n.radius, n.color, n.opacity);
        } else {
            ui.rrect(x, y, w, h, n.radius, n.color);
        }
        const int tw = ui.font_width(font, n.text);
        const int tx = x + (w - tw) / 2;
        const int ty = y + (h - font->line_height) / 2;
        int clip_y0 = y + bw;
        int clip_y1 = y + h - bw - 1;
        if (ty < clip_y0) clip_y0 = ty;
        if (ty + font->line_height - 1 > clip_y1) {
            clip_y1 = ty + font->line_height - 1;
        }
        ui.push_clip(x + bw, clip_y0, x + w - bw - 1, clip_y1);
        ui.font(font, tx, ty, n.text_color, n.text);
        ui.pop_clip();
        break;
    }
    }

    if (n.hit_enabled && n.id) {
        ui.hit(n.id, x, y, w, h);
    }

    if (n.clip_children) {
        ui.push_clip(x + bw, y + bw, x + w - bw - 1, y + h - bw - 1);
    }
    for (int child = n.first_child; child >= 0; child = nodes_[child].next_sibling) {
        emit_node(child, ui);
    }
    if (n.clip_children) {
        ui.pop_clip();
    }

    if ((Kind)n.kind == Kind::ScrollView && n.scroll_max > 0) {
        const int sb_x = x + w - bw - 5;
        const int sb_y = y + bw + 2;
        const int sb_h = h - bw * 2 - 4;
        int thumb_h = sb_h * h / n.content_h;
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > sb_h) thumb_h = sb_h;
        const int thumb_y = sb_y + (sb_h - thumb_h) * n.scroll_y / n.scroll_max;
        ui.rect(sb_x, sb_y, 3, sb_h, UI_COLOR_DIM);
        ui.rect(sb_x, thumb_y, 3, thumb_h, UI_COLOR_FG);
    }
}

bool Scene::is_effectively_visible(int index) const
{
    const NodeData &n = nodes_[index];
    if (!n.visible) {
        return false;
    }
    for (int p = n.parent; p > 0; p = nodes_[p].parent) {
        if (!nodes_[p].visible) {
            return false;
        }
    }
    return true;
}

void Scene::damage_prev_subtree(int index)
{
    for (int i = 1; i < MAX_NODES; i++) {
        NodeData &n = nodes_[i];
        if (!n.used || !n.prev_valid || !n.prev_effective_visible) {
            continue;
        }
        bool inside = i == index;
        for (int p = n.parent; !inside && p > 0; p = nodes_[p].parent) {
            if (p == index) {
                inside = true;
            }
        }
        if (inside) {
            uni_app_request_damage(n.prev_x, n.prev_y,
                                   n.prev_x + n.prev_w - 1,
                                   n.prev_y + n.prev_h - 1);
        }
    }
}

void Scene::emit(UiBuilder &ui)
{
    wrap_count_ = 0;
    if (layout_dirty_) {
        layout_node(0);
        layout_dirty_ = false;
    }
    const int scene_w = nodes_[0].global_w > 0 ? nodes_[0].global_w : 410;
    for (int i = 0; i < MAX_NODES; i++) {
        NodeData &n = nodes_[i];
        if (!n.used) {
            continue;
        }
        const bool text_node = (Kind)n.kind == Kind::Label ||
                               (Kind)n.kind == Kind::Button;
        const int dmargin = (Kind)n.kind == Kind::Wheel ? 4 : 0;
        const bool now_visible = is_effectively_visible(i);
        const bool bounds_changed =
            !n.prev_valid || n.prev_x != n.global_x || n.prev_y != n.global_y ||
            n.prev_w != n.global_w || n.prev_h != n.global_h;
        if (n.prev_valid && n.prev_effective_visible &&
            (!now_visible || bounds_changed)) {
            if (text_node) {
                uni_app_request_damage(0, n.prev_y - 4, scene_w - 1,
                                       n.prev_y + n.prev_h - 1 + 4);
            } else {
                uni_app_request_damage(n.prev_x - dmargin, n.prev_y - dmargin,
                                       n.prev_x + n.prev_w - 1 + dmargin,
                                       n.prev_y + n.prev_h - 1 + dmargin);
            }
        }
        if (now_visible &&
            (!n.prev_valid || !n.prev_effective_visible || bounds_changed ||
             n.damage_dirty)) {
            if (text_node) {
                uni_app_request_damage(0, n.global_y - 4, scene_w - 1,
                                       n.global_y + n.global_h - 1 + 4);
            } else {
                uni_app_request_damage(n.global_x - dmargin, n.global_y - dmargin,
                                       n.global_x + n.global_w - 1 + dmargin,
                                       n.global_y + n.global_h - 1 + dmargin);
            }
        }
        n.prev_x = n.global_x;
        n.prev_y = n.global_y;
        n.prev_w = n.global_w;
        n.prev_h = n.global_h;
        n.prev_effective_visible = now_visible;
        n.prev_valid = true;
        n.damage_dirty = false;
    }

    const NodeData &root = nodes_[0];
    for (int child = root.first_child; child >= 0; child = nodes_[child].next_sibling) {
        emit_node(child, ui);
    }
}


Scene *create_psram_scene()
{
    void *memory = heap_caps_aligned_alloc(16, sizeof(Scene),
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) {
        ESP_LOGE("UNI_SCENE", "PSRAM scene allocation failed (%u bytes)",
                 (unsigned)sizeof(Scene));
        return nullptr;
    }
    Scene *scene = new (memory) Scene();
    ESP_LOGI("UNI_SCENE", "scene -> PSRAM %p (%u bytes)", scene,
             (unsigned)sizeof(Scene));
    return scene;
}

void destroy_psram_scene(Scene *scene)
{
    if (!scene) {
        return;
    }
    scene->~Scene();
    heap_caps_free(scene);
}

void Overlay::create(Scene &scene, Node parent, Rect panel_rect,
                     uint16_t backdrop_color, uint16_t panel_color,
                     uint8_t backdrop_opacity)
{
    scene_ = &scene;
    backdrop_ = scene.create(parent, Kind::Panel);
    scene.set_rect(backdrop_, {0, 0, 410, 502});
    scene.set_color(backdrop_, backdrop_color);
    scene.set_opacity(backdrop_, backdrop_opacity);
    scene.set_hit_enabled(backdrop_, true);
    scene.set_on_tap(backdrop_, backdrop_tap, this);

    panel_ = scene.create(backdrop_, Kind::Panel);
    scene.set_rect(panel_, panel_rect);
    scene.set_radius(panel_, 16);
    scene.set_color(panel_, panel_color);
    scene.set_opacity(panel_, 190);
    scene.set_hit_enabled(panel_, true);
    scene.set_on_tap(panel_, panel_tap, this);

    visible_ = false;
    scene.set_visible(backdrop_, false);
}

void Overlay::set_visible(bool visible)
{
    if (!scene_ || !backdrop_) {
        return;
    }
    visible_ = visible;
    scene_->set_visible(backdrop_, visible);
    uni_app_request_redraw();
}

void Overlay::set_on_close(TapCallback callback, void *user)
{
    on_close_ = callback;
    close_user_ = user;
}

bool Overlay::backdrop_tap(void *user, Node node, int x, int y)
{
    (void)node;
    (void)x;
    (void)y;
    Overlay *overlay = static_cast<Overlay *>(user);
    if (!overlay) {
        return false;
    }
    overlay->hide();
    if (overlay->on_close_) {
        overlay->on_close_(overlay->close_user_, overlay->backdrop_, x, y);
    }
    return true;
}

bool Overlay::panel_tap(void *user, Node node, int x, int y)
{
    (void)user;
    (void)node;
    (void)x;
    (void)y;
    return true;
}

void Pager::configure(int page_count, int page_height)
{
    page_count_ = page_count > 0 ? page_count : 1;
    page_height_ = page_height > 0 ? page_height : 1;
    const float max_offset = (float)(page_count_ - 1) * (float)page_height_;
    if (offset_ < 0.0f) offset_ = 0.0f;
    if (offset_ > max_offset) offset_ = max_offset;
    target_ = offset_;
}

void Pager::reset()
{
    offset_ = 0.0f;
    target_ = 0.0f;
    active_ = false;
    dragging_ = false;
    velocity_ = 0.0f;
    redraw_ = true;
}

int Pager::page_y(int page) const
{
    return page * page_height_ - (int)(offset_ + 0.5f);
}

bool Pager::dispatch_touch(TouchPhase phase, int x, int y, int dx, int dy)
{
    (void)x;
    (void)dx;
    if (phase == TouchPhase::Cancel) {
        active_ = false;
        dragging_ = false;
        velocity_ = 0.0f;
        target_ = offset_;
        return true;
    }
    if (phase == TouchPhase::Down) {
        active_ = true;
        dragging_ = false;
        start_y_ = y;
        start_offset_ = offset_;
        target_ = offset_;
        velocity_ = 0.0f;
        last_us_ = (uint32_t)esp_timer_get_time();
        return true;
    }
    if (!active_) {
        return false;
    }
    const uint32_t now = (uint32_t)esp_timer_get_time();
    if (phase == TouchPhase::Move) {
        const int delta = y - start_y_;
        if (delta > 8 || delta < -8) {
            dragging_ = true;
        }
        if (dragging_) {
            const float next = start_offset_ - (float)delta;
            const float max_offset = (float)(page_count_ - 1) * (float)page_height_;
            float clamped = next;
            if (clamped < 0.0f) clamped = 0.0f;
            if (clamped > max_offset) clamped = max_offset;
            const uint32_t dt_us = now - last_us_;
            if (dt_us > 1000 && dt_us < 100000) {
                velocity_ = (clamped - offset_) * 1000000.0f / (float)dt_us;
            }
            offset_ = clamped;
            redraw_ = true;
        }
        last_us_ = now;
        return true;
    }
    if (phase == TouchPhase::Up) {
        if (dragging_) {
            int page = (int)roundf(offset_ / (float)page_height_);
            if (velocity_ > 300.0f) page++;
            else if (velocity_ < -300.0f) page--;
            if (page < 0) page = 0;
            if (page >= page_count_) page = page_count_ - 1;
            target_ = (float)page * (float)page_height_;
            redraw_ = true;
        }
        active_ = false;
        dragging_ = false;
        return true;
    }
    return false;
}

void Pager::update(uint32_t now_us)
{
    if (active_ || dragging_) {
        return;
    }
    const float diff = target_ - offset_;
    if (fabsf(diff) < 0.5f) {
        if (offset_ != target_) {
            offset_ = target_;
            redraw_ = true;
        }
        return;
    }
    static uint32_t last_update_us;
    if (last_update_us == 0) {
        last_update_us = now_us;
    }
    uint32_t dt_us = now_us - last_update_us;
    last_update_us = now_us;
    if (dt_us == 0 || dt_us > 50000) dt_us = 16000;
    const float dt = (float)dt_us / 1000000.0f;
    offset_ += diff * fminf(1.0f, dt * 14.0f);
    redraw_ = true;
}

bool Pager::consume_redraw()
{
    const bool result = redraw_;
    redraw_ = false;
    return result;
}

bool List::create(Scene &scene, Node parent, Rect rect,
                  const char *const *items, int count, int row_h)
{
    if (scene_ || !items || count < 0) {
        return false;
    }
    scene_ = &scene;
    rect_ = rect;
    row_h_ = row_h > 0 ? row_h : 44;
    row_h_px_ = row_h_;
    count_ = count > MAX_ITEMS ? MAX_ITEMS : count;

    list_ = scene.create(parent, Kind::ScrollView);
    scene.set_rect(list_, rect);
    scene.set_color(list_, UI_COLOR_BG);
    scene.set_layout(list_, Layout::Column);
    scene.set_padding(list_, pad_l_, pad_t_, pad_r_, pad_b_);
    scene.set_gap(list_, gap_);
    scene.set_hit_enabled(list_, true);
    scene.set_clip_children(list_, true);
    row_w_ = rect.w - pad_l_ - pad_r_;

    for (int i = 0; i < count_; i++) {
        rows_[i] = scene.create(list_, Kind::Button);
        scene.set_rect(rows_[i], {0, 0, row_w_, row_h_});
        scene.set_radius(rows_[i], radius_);
        scene.set_text_color(rows_[i], text_color_);
        scene.set_text(rows_[i], items[i]);
        scene.set_font(rows_[i], font_);
        scene.set_on_tap(rows_[i], row_tap, this);
    }
    apply_colors();
    return true;
}

void List::set_on_select(SelectCallback callback, void *user)
{
    on_select_ = callback;
    select_user_ = user;
}

void List::set_selected(int index)
{
    selected_ = (index >= 0 && index < count_) ? index : -1;
    apply_colors();
    if (scene_) {
        uni_app_request_redraw();
    }
}

void List::set_colors(uint16_t row, uint16_t selected)
{
    row_color_ = row;
    selected_color_ = selected;
    apply_colors();
    if (scene_) {
        uni_app_request_redraw();
    }
}

void List::set_text_colors(uint16_t text, uint16_t selected_text)
{
    text_color_ = text;
    selected_text_color_ = selected_text;
    apply_colors();
    if (scene_) {
        uni_app_request_redraw();
    }
}

void List::set_font(const uni_font_t *font)
{
    font_ = font ? font : &uni_font_cyr24;
    if (!scene_) {
        return;
    }
    for (int i = 0; i < count_; i++) {
        scene_->set_font(rows_[i], font_);
    }
    uni_app_request_redraw();
}

void List::set_radius(int radius)
{
    radius_ = radius;
    if (!scene_) {
        return;
    }
    for (int i = 0; i < count_; i++) {
        scene_->set_radius(rows_[i], radius_);
    }
    uni_app_request_redraw();
}

void List::set_padding(int left, int top, int right, int bottom)
{
    pad_l_ = left;
    pad_t_ = top;
    pad_r_ = right;
    pad_b_ = bottom;
    if (!scene_) {
        return;
    }
    scene_->set_padding(list_, pad_l_, pad_t_, pad_r_, pad_b_);
    apply_row_rects();
    uni_app_request_redraw();
}

void List::set_gap(int gap)
{
    gap_ = gap;
    if (scene_) {
        scene_->set_gap(list_, gap_);
        uni_app_request_redraw();
    }
}

Node List::row_node(int index) const
{
    return (index >= 0 && index < count_) ? rows_[index] : 0;
}

bool List::row_tap(void *user, Node node, int x, int y)
{
    (void)x;
    (void)y;
    List *list = static_cast<List *>(user);
    if (!list || !list->scene_) {
        return false;
    }
    for (int i = 0; i < list->count_; i++) {
        if (list->rows_[i] == node) {
            list->set_selected(i);
            if (list->on_select_) {
                list->on_select_(list->select_user_, i);
            }
            return true;
        }
    }
    return false;
}

void List::apply_colors()
{
    if (!scene_) {
        return;
    }
    scene_->set_color(list_, UI_COLOR_BG);
    for (int i = 0; i < count_; i++) {
        const bool active = i == selected_;
        scene_->set_color(rows_[i], active ? selected_color_ : row_color_);
        scene_->set_text_color(rows_[i], active ? selected_text_color_ : text_color_);
    }
}

void List::apply_row_rects()
{
    if (!scene_) {
        return;
    }
    row_w_ = rect_.w - pad_l_ - pad_r_;
    for (int i = 0; i < count_; i++) {
        scene_->set_rect(rows_[i], {0, 0, row_w_, row_h_});
    }
}

bool Dropdown::create(Scene &scene, Node parent, Rect field, Rect list,
                      const char *const *items, int count, int selected,
                      int row_h)
{
    if (scene_ || !items || count < 0) {
        return false;
    }
    scene_ = &scene;
    items_ = items;
    count_ = count > MAX_ITEMS ? MAX_ITEMS : count;
    selected_ = (selected >= 0 && selected < count_) ? selected : 0;

    field_ = scene.create(parent, Kind::Button);
    scene.set_rect(field_, field);
    scene.set_radius(field_, 10);
    scene.set_color(field_, ui_color_be(30, 30, 30));
    scene.set_border(field_, 2, UI_COLOR_FG);
    scene.set_text_color(field_, UI_COLOR_FG);
    scene.set_font(field_, &uni_font_cyr24);
    scene.set_on_tap(field_, field_tap, this);

    if (!list_.create(scene, parent, list, items, count_, row_h)) {
        return false;
    }
    list_.set_selected(selected_);
    list_.set_on_select(list_select, this);
    list_.set_colors(UI_COLOR_BAR, UI_COLOR_ORANGE);
    refresh_field();
    set_open(false);
    return true;
}

void Dropdown::set_on_change(ChangeCallback callback, void *user)
{
    on_change_ = callback;
    change_user_ = user;
}

void Dropdown::set_selected(int index)
{
    if (!scene_ || count_ <= 0) {
        return;
    }
    if (index < 0) index = 0;
    if (index >= count_) index = count_ - 1;
    selected_ = index;
    list_.set_selected(index);
    refresh_field();
    uni_app_request_redraw();
}

void Dropdown::select(int index, bool notify)
{
    if (!scene_ || count_ <= 0) {
        return;
    }
    if (index < 0 || index >= count_) {
        return;
    }
    selected_ = index;
    list_.set_selected(index);
    refresh_field();
    set_open(false);
    if (notify && on_change_) {
        on_change_(change_user_, index);
    }
}

void Dropdown::set_open(bool open)
{
    if (!scene_) {
        return;
    }
    open_ = open;
    scene_->set_visible(list_.node(), open_);
    uni_app_request_redraw();
}

void Dropdown::toggle()
{
    set_open(!open_);
}

void Dropdown::set_row_colors(uint16_t row, uint16_t selected)
{
    list_.set_colors(row, selected);
}

void Dropdown::set_field_colors(uint16_t bg, uint16_t text, uint16_t border)
{
    if (!scene_) {
        return;
    }
    scene_->set_color(field_, bg);
    scene_->set_text_color(field_, text);
    scene_->set_border(field_, 2, border);
    uni_app_request_redraw();
}

bool Dropdown::field_tap(void *user, Node node, int x, int y)
{
    (void)node;
    (void)x;
    (void)y;
    Dropdown *dropdown = static_cast<Dropdown *>(user);
    if (!dropdown) {
        return false;
    }
    dropdown->toggle();
    return true;
}

void Dropdown::list_select(void *user, int index)
{
    Dropdown *dropdown = static_cast<Dropdown *>(user);
    if (dropdown) {
        dropdown->select(index, true);
    }
}

void Dropdown::refresh_field()
{
    if (!scene_ || !items_ || count_ <= 0) {
        return;
    }
    if (selected_ < 0) selected_ = 0;
    if (selected_ >= count_) selected_ = count_ - 1;
    scene_->set_text(field_, items_[selected_]);
    uni_app_request_redraw();
}

}  // namespace uni_scene
