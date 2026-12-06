#include "uni_scene.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "esp_timer.h"

namespace uni_scene {

static int wrap_index(int value, int count)
{
    if (count <= 0) return 0;
    int v = value % count;
    return v < 0 ? v + count : v;
}

Scene::Scene() : root_(0), layout_dirty_(true), redraw_requested_(false), touch_capture_(0), scroll_capture_(0), scroll_inertia_(0), scroll_target_(0), wheel_capture_(0), wheel_inertia_(0), wheel_start_y(0), wheel_start_offset(0.0f), scroll_start_y(0), scroll_start_offset(0), scroll_last_y(0), scroll_last_us(0), scroll_velocity(0.0f), scroll_moved(false)
{
    memset(nodes_, 0, sizeof(nodes_));
    NodeData &root = nodes_[0];
    root.used = true;
    root.visible = true;
    root.generation = 1;
    root.kind = (uint8_t)Kind::Panel;
    root.text_align = (uint8_t)TextAlign::Left;
    root.color = UI_COLOR_BG;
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
        n.text_color = UI_COLOR_FG;
        n.font = &uni_font_cyr24;
        n.hit_enabled = (kind == Kind::Button) || (kind == Kind::Wheel);
        n.clip_children = (kind == Kind::ScrollView);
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
    mark_dirty();
}

void Scene::set_text_color(Node node, uint16_t color)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->text_color = color;
    mark_dirty();
}

void Scene::set_radius(Node node, int radius)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->radius = radius;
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

void Scene::set_font(Node node, const uni_font_t *font)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->font = font ? font : &uni_font_cyr24;
    mark_dirty();
}

void Scene::set_text(Node node, const char *text)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    snprintf(n->text, sizeof(n->text), "%s", text ? text : "");
    mark_dirty();
}

void Scene::set_text_align(Node node, TextAlign align)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->text_align = (uint8_t)align;
    mark_dirty();
}

void Scene::set_visible(Node node, bool visible)
{
    NodeData *n = resolve(node);
    if (!n) {
        return;
    }
    n->visible = visible;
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
    mark_dirty();
}

int Scene::wheel_selected(Node node) const
{
    const NodeData *n = resolve(node);
    return n ? n->wheel.selected : 0;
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

bool Scene::dispatch_tap(int x, int y)
{
    const Node hit = hit_test(x, y);
    if (!hit) {
        return false;
    }
    return bubble_tap(index_of(hit), x, y);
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
    if (phase == TouchPhase::Down) {
        touch_capture_ = 0;
        wheel_capture_ = 0;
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
            mark_dirty();
            redraw_requested_ = true;
            return true;
        }
        if (phase == TouchPhase::Up) {
            w.wheel.selected = wrap_index((int)roundf(w.wheel.offset), w.wheel.count);
            w.wheel_tag++;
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

    int cursor = 0;

    for (int child = n.first_child; child >= 0; child = nodes_[child].next_sibling) {
        NodeData &c = nodes_[child];
        if ((Layout)n.layout == Layout::Row) {
            int offset = 0;
            if (c.rect.h < content_h) {
                if ((CrossAlign)n.cross_align == CrossAlign::Center) {
                    offset = (content_h - c.rect.h) / 2;
                } else if ((CrossAlign)n.cross_align == CrossAlign::End) {
                    offset = content_h - c.rect.h;
                }
            }
            c.global_x = content_x + cursor;
            c.global_y = content_y + offset;
            c.global_w = c.rect.w;
            c.global_h = c.rect.h;
            cursor += c.rect.w + n.gap;
        } else if ((Layout)n.layout == Layout::Column) {
            int offset = 0;
            if (c.rect.w < content_w) {
                if ((CrossAlign)n.cross_align == CrossAlign::Center) {
                    offset = (content_w - c.rect.w) / 2;
                } else if ((CrossAlign)n.cross_align == CrossAlign::End) {
                    offset = content_w - c.rect.w;
                }
            }
            c.global_x = content_x + offset;
            c.global_y = content_y + cursor;
            c.global_w = c.rect.w;
            c.global_h = c.rect.h;
            cursor += c.rect.h + n.gap;
        } else {
            c.global_x = n.global_x + c.rect.x;
            c.global_y = n.global_y + c.rect.y;
            c.global_w = c.rect.w;
            c.global_h = c.rect.h;
        }
        layout_node(child);
    }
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
            ui.rrect(x + bw, y + bw, w - bw * 2, h - bw * 2,
                     n.radius > bw ? n.radius - bw : 0, n.color);
        } else if (n.id) {
            ui.panel(n.id, x, y, w, h, n.radius, n.color, n.tag);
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
        if (n.wheel_field.box_w <= 0) n.wheel_field.box_w = w - 20;
        if (n.wheel_field.box_h <= 0) n.wheel_field.box_h = h / 3;
        ui.wheel_field(n.id, &n.wheel_field, n.wheel_tag);
        break;
    }
    case Kind::Label: {
        const uni_font_t *font = n.font ? n.font : &uni_font_cyr24;
        const int tw = ui.font_width(font, n.text);
        int tx = x;
        if ((TextAlign)n.text_align == TextAlign::Center) {
            tx = x + (w - tw) / 2;
        } else if ((TextAlign)n.text_align == TextAlign::Right) {
            tx = x + w - tw;
        }
        const int ty = y + (h - font->line_height) / 2;
        ui.font(font, tx, ty, n.text_color, n.text);
        break;
    }
    case Kind::Button: {
        const uni_font_t *font = n.font ? n.font : &uni_font_cyr24;
        if (bw > 0) {
            ui.rrect(x, y, w, h, n.radius, n.border_color);
            ui.rrect(x + bw, y + bw, w - bw * 2, h - bw * 2,
                     n.radius > bw ? n.radius - bw : 0, n.color);
        } else if (n.id) {
            ui.panel(n.id, x, y, w, h, n.radius, n.color, n.tag);
        } else {
            ui.rrect(x, y, w, h, n.radius, n.color);
        }
        const int tw = ui.font_width(font, n.text);
        const int tx = x + (w - tw) / 2;
        const int ty = y + (h - font->line_height) / 2;
        ui.font(font, tx, ty, n.text_color, n.text);
        break;
    }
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

void Scene::emit(UiBuilder &ui)
{
    if (layout_dirty_) {
        layout_node(0);
        layout_dirty_ = false;
    }
    const NodeData &root = nodes_[0];
    for (int child = root.first_child; child >= 0; child = nodes_[child].next_sibling) {
        emit_node(child, ui);
    }
}

}  // namespace uni_scene
