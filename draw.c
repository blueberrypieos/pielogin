/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <cairo/cairo.h>
#include <stdio.h>
#include <string.h>
#include "greeter.h"

enum { WHITE = 0xf5f8ff, MUTED = 0xb4c5e4, FOCUS = 0xa1f1e3, INK = 0x102640,
       TILE = 0x263c60, PRIMARY = 0x3559b1, WARN = 0xffbcad };

static void color(cairo_t *c, unsigned rgb)
{
    cairo_set_source_rgb(c, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
}

static void box(cairo_t *c, struct rect b, int r, unsigned rgb)
{
    const double q = 1.57079632679;
    color(c, rgb);
    cairo_new_sub_path(c);
    cairo_arc(c, b.x + b.w - r, b.y + r, r, -q, 0);
    cairo_arc(c, b.x + b.w - r, b.y + b.h - r, r, 0, q);
    cairo_arc(c, b.x + r, b.y + b.h - r, r, q, 2 * q);
    cairo_arc(c, b.x + r, b.y + r, r, 2 * q, 3 * q);
    cairo_close_path(c);
    cairo_fill(c);
}

static void text(cairo_t *c, const char *label, double x, double y,
                 int size, int max, int center, int bold, unsigned rgb)
{
    cairo_save(c);
    cairo_select_font_face(c, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(c, size);
    cairo_text_extents_t e;
    cairo_text_extents(c, label, &e);
    double width = e.x_advance;
    if (width > max) {
        double smaller = size * max / width;
        cairo_set_font_size(c, smaller < 12 ? 12 : smaller);
        cairo_text_extents(c, label, &e);
        width = e.x_advance < max ? e.x_advance : max;
    }
    double start = center ? x - width / 2 : x;
    cairo_rectangle(c, start - 1, y - size, max + 2, size * 1.4);
    cairo_clip(c);
    color(c, rgb);
    cairo_move_to(c, start, y);
    cairo_show_text(c, label);
    cairo_restore(c);
}

static void picker(cairo_t *c, const struct view *v)
{
    text(c, "Who’s signing in?", 68, 68, 31, 410, 0, 1, WHITE);
    text(c, "PIE", 542, 65, 21, 64, 1, 1, FOCUS);
    unsigned first = v->index / PAGE_SIZE * PAGE_SIZE;
    for (unsigned i = first; i < first + PAGE_SIZE && i < v->count; ++i) {
        int y = 100 + (i - first) * 78;
        int on = v->index == i;
        box(c, (struct rect){68, y, 504, 70}, 15, on ? FOCUS : TILE);
        box(c, (struct rect){88, y + 14, 42, 42}, 21, on ? INK : PRIMARY);
        color(c, WHITE);
        cairo_arc(c, 109, y + 29, 6, 0, 6.29);
        cairo_fill(c);
        cairo_arc(c, 109, y + 46, 10, 3.14159, 6.28318);
        cairo_fill(c);
        text(c, v->users[i].real, 149, y + 32, 21, 355, 0, 1, on ? INK : WHITE);
        text(c, v->users[i].name, 150, y + 54, 15, 355, 0, 0, on ? INK : MUTED);
        if (on)
            text(c, "›", 540, y + 45, 32, 30, 1, 1, INK);
    }
    if (first)
        text(c, "‹ Previous", 125, 440, 16, 120, 1, 1, FOCUS);
    if (first + PAGE_SIZE < v->count)
        text(c, "Next ›", 515, 440, 16, 120, 1, 1, FOCUS);
    if (v->error[0])
        text(c, v->error, 320, 440, 15, 230, 1, 1, WARN);
    else
        text(c, "A  /  Enter to select", 320, 440, 15, 230, 1, 0, MUTED);
}

static void password(cairo_t *c, const struct view *v)
{
    text(c, v->users[v->index].real, 30, 43, 25, 355, 0, 1, WHITE);
    text(c, v->users[v->index].name, 503, 41, 16, 200, 1, 0, MUTED);
    box(c, (struct rect){30, 61, 578, 55}, 12, INK);
    if (!v->password[0])
        text(c, "Password", 49, 96, 20, 400, 0, 0, MUTED);
    int n = 0;
    color(c, FOCUS);
    for (const unsigned char *p = (const unsigned char *)v->password; *p && n < 38; ++p) {
        if ((*p & 0xc0) != 0x80) {
            cairo_arc(c, 53 + n++ * 14, 88, 4, 0, 6.29);
            cairo_fill(c);
        }
    }
    text(c, v->error, 32, 143, 16, 575, 0, 1, WARN);
    for (int i = 0; i < KEYS; ++i) {
        struct rect b = key_box(i);
        int on = v->key == i;
        int accent = (i == 40 && v->shift) || i == 45;
        char buf[2];
        box(c, b, 9, on ? FOCUS : accent ? PRIMARY : TILE);
        text(c, key_label(v, i, buf), b.x + b.w / 2., b.y + 31,
             i < CHAR_KEYS ? 23 : 16, b.w - 8, 1, 1, on ? INK : WHITE);
    }
    text(c, "A  Select      B  Backspace      Enter  Sign in      Esc  Cancel",
         320, 457, 15, 576, 1, 0, MUTED);
}

void draw(struct view *v, unsigned char *pixels, int w, int h)
{
    cairo_surface_t *surface = cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_ARGB32,
                                                                  w, h, w * 4);
    cairo_t *c = cairo_create(surface);
    cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, w, h);
    cairo_pattern_add_color_stop_rgb(bg, 0, .10, .17, .32);
    cairo_pattern_add_color_stop_rgb(bg, 1, .035, .065, .15);
    cairo_set_source(c, bg);
    cairo_paint(c);
    cairo_pattern_destroy(bg);
    double scale = scale_for(w, h);
    cairo_translate(c, (w - 640 * scale) / 2, (h - 480 * scale) / 2);
    cairo_scale(c, scale, scale);
    if (v->editing)
        password(c, v);
    else
        picker(c, v);
    cairo_destroy(c);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);
}
