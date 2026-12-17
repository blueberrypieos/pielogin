/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <sys/mman.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "xdg-shell.h"
#include "pie-gamepad.h"
#include "greeter.h"

struct frame {
    struct wl_buffer *buffer;
    unsigned char *pixels;
    int w, h, busy;
};

static struct {
    struct view view;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm;
    struct wl_surface *surface, *cursor;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct wl_touch *touch;
    struct pie_gamepad_manager_v1 *manager;
    struct pie_gamepad_seat_v1 *pads;
    struct xkb_context *ctx;
    struct xkb_state *state;
    struct frame frames[2], arrow;
    int w, h, configured;
    double x, y;
} app;

static void released(void *data, struct wl_buffer *buffer)
{
    struct frame *f = data;
    f->busy = 0;
}

static const struct wl_buffer_listener buffer_events = { .release = released };

static int allocate(struct frame *f, int w, int h)
{
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192)
        return -1;
    if (w == f->w && h == f->h)
        return 0;
    char path[PATH_MAX];
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (!dir || snprintf(path, sizeof(path), "%s/greeter-XXXXXX", dir) >= (int)sizeof(path))
        return -1;
    int fd = mkstemp(path);
    if (fd < 0)
        return -1;
    int size = w * h * 4;
    if (unlink(path) || ftruncate(fd, size)) {
        close(fd);
        return -1;
    }
    void *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return -1;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(app.shm, fd, size);
    close(fd);
    struct wl_buffer *b = pool ? wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
                                                          WL_SHM_FORMAT_ARGB8888) : NULL;
    if (pool)
        wl_shm_pool_destroy(pool);
    if (!b) {
        munmap(pixels, size);
        return -1;
    }
    if (f->buffer) {
        wl_buffer_destroy(f->buffer);
        munmap(f->pixels, f->w * f->h * 4);
    }
    *f = (struct frame){ b, pixels, w, h, 0 };
    wl_buffer_add_listener(b, &buffer_events, f);
    return 0;
}

static void attach(struct wl_surface *surface, struct frame *f)
{
    f->busy = 1;
    wl_surface_attach(surface, f->buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, f->w, f->h);
    wl_surface_commit(surface);
}

static int paint(void)
{
    if (!app.configured || !app.view.dirty)
        return 0;
    struct frame *f = &app.frames[app.frames[0].busy];
    if (f->busy)
        return 0;
    if (allocate(f, app.w, app.h))
        return -1;
    draw(&app.view, f->pixels, app.w, app.h);
    attach(app.surface, f);
    app.view.dirty = 0;
    return 0;
}

static void move(wl_fixed_t x, wl_fixed_t y, int click)
{
    double scale = scale_for(app.w, app.h);
    app.x = (wl_fixed_to_double(x) - app.w / 2.) / scale + 320;
    app.y = (wl_fixed_to_double(y) - app.h / 2.) / scale + 240;
    point(&app.view, app.x, app.y, click);
}

static void pointer_enter(void *d, struct wl_pointer *p, uint32_t serial,
                          struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
    if (!app.cursor && !allocate(&app.arrow, 24, 24)) {
        app.cursor = wl_compositor_create_surface(app.compositor);
        uint32_t *pix = (uint32_t *)app.arrow.pixels;
        for (int row = 1; row < 22; ++row)
            for (int col = 1; col <= row * 2 / 3 + 1; ++col)
                pix[24 * row + col] = col == 1 || col > row * 2 / 3 || row == 21 ?
                    0xff101828 : 0xffffffff;
    }
    if (app.cursor) {
        wl_pointer_set_cursor(p, serial, app.cursor, 1, 1);
        if (!app.arrow.busy)
            attach(app.cursor, &app.arrow);
    }
    move(x, y, 0);
}

static void pointer_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {}
static void motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    move(x, y, 0);
}

static void click(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time,
                  uint32_t button, uint32_t state)
{
    if (button == 0x110 && state == WL_POINTER_BUTTON_STATE_PRESSED)
        point(&app.view, app.x, app.y, 1);
}

static void scroll(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t value)
{
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value)
        act(&app.view, value > 0 ? DOWN : UP);
}

static const struct wl_pointer_listener pointer_events = {
    .enter = pointer_enter, .leave = pointer_leave, .motion = motion,
    .button = click, .axis = scroll
};

static void touch_down(void *d, struct wl_touch *t, uint32_t serial, uint32_t time,
                       struct wl_surface *s, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
    move(x, y, 1);
}

static void touch_up(void *d, struct wl_touch *t, uint32_t serial, uint32_t time, int32_t id) {}
static void touch_motion(void *d, struct wl_touch *t, uint32_t time, int32_t id,
                         wl_fixed_t x, wl_fixed_t y) {}
static void touch_empty(void *d, struct wl_touch *t) {}
static const struct wl_touch_listener touch_events = {
    .down = touch_down, .up = touch_up, .motion = touch_motion,
    .frame = touch_empty, .cancel = touch_empty
};

static void keymap(void *d, struct wl_keyboard *k, uint32_t format, int fd, uint32_t len)
{
    xkb_state_unref(app.state);
    app.state = NULL;
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && len && len <= 16 * 1024 * 1024) {
        char *map = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            struct xkb_keymap *km = xkb_keymap_new_from_buffer(app.ctx, map, len - 1,
                XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
            munmap(map, len);
            if (km) {
                app.state = xkb_state_new(km);
                xkb_keymap_unref(km);
            }
        }
    }
    close(fd);
}

static void key_enter(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s,
                      struct wl_array *keys) {}
static void key_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {}
static void key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time,
                uint32_t code, uint32_t state)
{
    if (!app.state || state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;
    xkb_keycode_t kc = code + 8;
    switch (xkb_state_key_get_one_sym(app.state, kc)) {
    case XKB_KEY_Up: act(&app.view, UP); break;
    case XKB_KEY_Down: act(&app.view, DOWN); break;
    case XKB_KEY_Left: act(&app.view, LEFT); break;
    case XKB_KEY_Right: act(&app.view, RIGHT); break;
    case XKB_KEY_Return: case XKB_KEY_KP_Enter: act(&app.view, SUBMIT); break;
    case XKB_KEY_Escape: act(&app.view, CANCEL); break;
    case XKB_KEY_BackSpace: act(&app.view, ERASE); break;
    default: {
        char text[32];
        int n = xkb_state_key_get_utf8(app.state, kc, text, sizeof(text));
        if (n > 0 && n < (int)sizeof(text))
            type_text(&app.view, text);
        wipe(text, sizeof(text));
    }
    }
}

static void modifiers(void *d, struct wl_keyboard *k, uint32_t serial,
                      uint32_t down, uint32_t latched, uint32_t locked, uint32_t group)
{
    if (app.state)
        xkb_state_update_mask(app.state, down, latched, locked, 0, 0, group);
}

static const struct wl_keyboard_listener keyboard_events = {
    .keymap = keymap, .enter = key_enter, .leave = key_leave, .key = key, .modifiers = modifiers
};

static void capabilities(void *d, struct wl_seat *seat, uint32_t caps)
{
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app.pointer) {
        app.pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(app.pointer, &pointer_events, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app.pointer) {
        wl_pointer_destroy(app.pointer);
        app.pointer = NULL;
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app.keyboard) {
        app.keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(app.keyboard, &keyboard_events, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app.keyboard) {
        wl_keyboard_destroy(app.keyboard);
        app.keyboard = NULL;
    }
    if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !app.touch) {
        app.touch = wl_seat_get_touch(seat);
        wl_touch_add_listener(app.touch, &touch_events, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && app.touch) {
        wl_touch_destroy(app.touch);
        app.touch = NULL;
    }
}

static const struct wl_seat_listener seat_events = { .capabilities = capabilities };

typedef struct pie_gamepad_v1 pad_t;
static void pad_name(void *d, pad_t *p, const char *name) {}
static void pad_id(void *d, pad_t *p, uint32_t bus, uint32_t vendor, uint32_t id, uint32_t ver) {}
static void pad_buttons(void *d, pad_t *p, struct wl_array *buttons) {}
static void pad_info(void *d, pad_t *p, uint32_t code, int32_t min, int32_t max,
                     int32_t flat, int32_t fuzz, int32_t res) {}
static void pad_done(void *d, pad_t *p) {}
static void pad_focus(void *d, pad_t *p, uint32_t serial, struct wl_surface *s) {}
static void pad_frame(void *d, pad_t *p, uint32_t time) {}
static void pad_removed(void *d, pad_t *p) { pie_gamepad_v1_destroy(p); }

static void pad_button(void *d, pad_t *p, uint32_t time, uint32_t code, uint32_t state)
{
    if (state != PIE_GAMEPAD_V1_BUTTON_STATE_PRESSED)
        return;
    switch (code) {
    case 0x220: act(&app.view, UP); break;
    case 0x221: act(&app.view, DOWN); break;
    case 0x222: act(&app.view, LEFT); break;
    case 0x223: act(&app.view, RIGHT); break;
    case 0x130: act(&app.view, SELECT); break;
    case 0x131: act(&app.view, app.view.password[0] ? ERASE : CANCEL); break;
    case 0x13b: act(&app.view, SUBMIT); break;
    }
}

static void pad_axis(void *d, pad_t *p, uint32_t time, uint32_t code, int32_t value)
{
    if (code == 16 && value)
        act(&app.view, value < 0 ? LEFT : RIGHT);
    if (code == 17 && value)
        act(&app.view, value < 0 ? UP : DOWN);
}

static const struct pie_gamepad_v1_listener pad_events = {
    .name = pad_name, .id = pad_id, .buttons = pad_buttons, .axis_info = pad_info,
    .done = pad_done, .enter = pad_focus, .leave = pad_focus, .button = pad_button,
    .axis = pad_axis, .frame = pad_frame, .removed = pad_removed
};

static void pad_added(void *d, struct pie_gamepad_seat_v1 *seat, pad_t *p)
{
    pie_gamepad_v1_add_listener(p, &pad_events, NULL);
}

static const struct pie_gamepad_seat_v1_listener pads_events = { .gamepad = pad_added };

static void ping(void *d, struct xdg_wm_base *wm, uint32_t serial)
{
    xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_events = { .ping = ping };

static void global(void *d, struct wl_registry *r, uint32_t id, const char *name, uint32_t ver)
{
    if (!strcmp(name, "wl_compositor"))
        app.compositor = wl_registry_bind(r, id, &wl_compositor_interface, 1);
    if (!strcmp(name, "wl_shm"))
        app.shm = wl_registry_bind(r, id, &wl_shm_interface, 1);
    if (!strcmp(name, "xdg_wm_base")) {
        app.wm = wl_registry_bind(r, id, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(app.wm, &wm_events, NULL);
    }
    if (!strcmp(name, "wl_seat") && !app.seat) {
        app.seat = wl_registry_bind(r, id, &wl_seat_interface, 1);
        wl_seat_add_listener(app.seat, &seat_events, NULL);
    }
    if (!strcmp(name, "pie_gamepad_manager_v1"))
        app.manager = wl_registry_bind(r, id, &pie_gamepad_manager_v1_interface, 1);
    if (app.seat && app.manager && !app.pads) {
        app.pads = pie_gamepad_manager_v1_get_seat(app.manager, app.seat);
        pie_gamepad_seat_v1_add_listener(app.pads, &pads_events, NULL);
    }
}

static void removed(void *d, struct wl_registry *r, uint32_t id) {}
static const struct wl_registry_listener registry_events = { .global = global, .global_remove = removed };

static void configure(void *d, struct xdg_surface *s, uint32_t serial)
{
    xdg_surface_ack_configure(s, serial);
    app.configured = app.view.dirty = 1;
}

static void resize(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
    if (w > 0 && h > 0) {
        app.w = w;
        app.h = h;
    }
}

static void closed(void *d, struct xdg_toplevel *t) { app.view.done = 1; }
static const struct xdg_surface_listener surface_events = { .configure = configure };
static const struct xdg_toplevel_listener top_events = { .configure = resize, .close = closed };

int main(int argc, char **argv)
{
    if (argc != 1) {
        fputs("usage: pie-greeter\n", stderr);
        return 64;
    }
    signal(SIGPIPE, SIG_IGN);
    struct request list = { .op = LIST };
    struct reply reply;
    if (getuid() != GREETER_ID || geteuid() != GREETER_ID ||
        exchange(&list, &reply, &app.view.users))
        return 1;
    app.view.count = reply.count;
    app.w = 640;
    app.h = 480;
    app.ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct wl_display *display = wl_display_connect(NULL);
    if (!display || !app.ctx)
        return 1;
    struct wl_registry *r = wl_display_get_registry(display);
    wl_registry_add_listener(r, &registry_events, NULL);
    if (wl_display_roundtrip(display) < 0 || !app.wm || !app.shm || !app.compositor)
        return 1;
    app.surface = wl_compositor_create_surface(app.compositor);
    struct xdg_surface *s = xdg_wm_base_get_xdg_surface(app.wm, app.surface);
    xdg_surface_add_listener(s, &surface_events, NULL);
    struct xdg_toplevel *t = xdg_surface_get_toplevel(s);
    xdg_toplevel_add_listener(t, &top_events, NULL);
    xdg_toplevel_set_title(t, "Sign in");
    xdg_toplevel_set_app_id(t, "com.blueberrypieos.greeter");
    xdg_toplevel_set_fullscreen(t, NULL);
    wl_surface_commit(app.surface);
    while (!app.view.done && wl_display_dispatch(display) >= 0)
        if (paint())
            break;
    wipe(app.view.password, sizeof(app.view.password));
    wl_display_disconnect(display);
    return app.view.done ? 0 : 1;
}
