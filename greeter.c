/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <stdio.h>
#include <string.h>
#include "greeter.h"

static void submit(struct view *v)
{
    struct request request = { .op = v->editing ? LOGIN : PICK };
    struct reply answer = {0};
    strcpy(request.user, v->users[v->index].name);
    strcpy(request.password, v->password);
    wipe(v->password, sizeof(v->password));
    v->shift = v->symbols = v->key = 0;
    if (exchange(&request, &answer, NULL))
        strcpy(v->error, "Login service unavailable");
    else if (answer.status == OK)
        v->done = 1;
    else if (answer.status == PROMPT) {
        v->editing = 1;
        v->error[0] = 0;
    } else
        snprintf(v->error, sizeof(v->error), "%s", answer.message);
}

void type_text(struct view *v, const char *text)
{
    size_t n = strlen(v->password), added = strlen(text);
    if (!v->editing || !added || (unsigned char)*text < 32 || *text == 127)
        return;
    v->dirty = 1;
    if (n + added >= sizeof(v->password)) {
        strcpy(v->error, "Password is too long");
        return;
    }
    memcpy(v->password + n, text, added + 1);
    v->error[0] = 0;
    v->shift = 0;
}

struct rect key_box(int i)
{
    if (i < CHAR_KEYS)
        return (struct rect){ 30 + i % 10 * 58, 160 + i / 10 * 53, 54, 48 };
    int col = i - CHAR_KEYS;
    return (struct rect){ 30 + col * 97, 372, 92, 50 };
}

const char *key_label(const struct view *v, int i, char buf[2])
{
    static const char *const pages[] = {
        "1234567890" "qwertyuiop" "asdfghjkl'" "zxcvbnm,./",
        "!@#$%^&*()" "QWERTYUIOP" "ASDFGHJKL\"" "ZXCVBNM<>?",
        "1234567890" "!@#$%^&*()" "-_=+[]{}\\|" ";:'\",.<>/?",
        "~'!@#$%^&*" "()_-+={[}]" "\\|;:\"'<>/?" ".,\x60~!@#$%&"
    };
    if (i < CHAR_KEYS) {
        buf[0] = pages[2 * v->symbols + v->shift][i];
        buf[1] = 0;
        return buf;
    }
    const char *labels[] = { "Shift", v->symbols ? "ABC" : "#+=", "Space", "Delete", "Cancel", "OK" };
    return labels[i - CHAR_KEYS];
}

static void select_key(struct view *v)
{
    char text[2];
    switch (v->key) {
    case 40: v->shift ^= 1; break;
    case 41: v->symbols ^= 1; v->shift = 0; break;
    case 42: type_text(v, " "); break;
    case 43: act(v, ERASE); break;
    case 44: act(v, CANCEL); break;
    case 45: submit(v); break;
    default: type_text(v, key_label(v, v->key, text)); break;
    }
}

void act(struct view *v, enum action action)
{
    if (v->done)
        return;
    v->dirty = 1;
    if (!v->editing) {
        v->error[0] = 0;
        if (action == UP || action == LEFT)
            v->index = v->index ? v->index - 1 : v->count - 1;
        if (action == DOWN || action == RIGHT)
            v->index = (v->index + 1) % v->count;
        if (action == SELECT || action == SUBMIT)
            submit(v);
        return;
    }
    int k = v->key, row = k / 10, width = row == 4 ? 6 : 10;
    switch (action) {
    case LEFT: v->key = row * 10 + (k % 10 + width - 1) % width; break;
    case RIGHT: v->key = row * 10 + (k % 10 + 1) % width; break;
    case UP:
    case DOWN: {
        int next = (row + (action == UP ? 4 : 1)) % 5;
        int col = (2 * (k % 10) + 1) * (next == 4 ? 6 : 10) / (2 * width);
        v->key = next * 10 + col;
        break;
    }
    case SELECT: select_key(v); break;
    case SUBMIT: submit(v); break;
    case ERASE: {
        size_t n = strlen(v->password);
        while (n) {
            unsigned char c = v->password[--n];
            v->password[n] = 0;
            if ((c & 0xc0) != 0x80)
                break;
        }
        v->error[0] = 0;
        break;
    }
    case CANCEL:
        wipe(v->password, sizeof(v->password));
        v->error[0] = 0;
        v->editing = 0;
        break;
    }
}

static int inside(struct rect b, double x, double y)
{
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

void point(struct view *v, double x, double y, int click)
{
    if (v->editing) {
        for (int k = 0; k < KEYS; ++k) {
            if (inside(key_box(k), x, y)) {
                v->dirty |= k != v->key;
                v->key = k;
                if (click)
                    act(v, SELECT);
                return;
            }
        }
        return;
    }
    unsigned first = v->index / PAGE_SIZE * PAGE_SIZE;
    for (unsigned i = first; i < first + PAGE_SIZE && i < v->count; ++i) {
        if (inside((struct rect){ 68, 100 + (i - first) * 78, 504, 70 }, x, y)) {
            v->dirty |= i != v->index;
            v->index = i;
            if (click)
                act(v, SELECT);
            return;
        }
    }
    if (click && v->count > PAGE_SIZE && y >= 410 && y < 457) {
        if (x >= 68 && x < 190 && first)
            v->index = first - PAGE_SIZE;
        if (x >= 450 && x < 572 && first + PAGE_SIZE < v->count)
            v->index = first + PAGE_SIZE;
        v->dirty = 1;
    }
}

double scale_for(int w, int h)
{
    return w * 3 < h * 4 ? w / 640.0 : h / 480.0;
}
