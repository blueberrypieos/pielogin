/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#pragma once
#include "wire.h"

enum action { UP, DOWN, LEFT, RIGHT, SELECT, SUBMIT, ERASE, CANCEL };
enum { PAGE_SIZE = 4, CHAR_KEYS = 40, KEYS = 46 };

struct view {
    struct identity *users;
    unsigned count, index;
    int key, editing, shift, symbols, dirty, done;
    char password[PASS_SIZE], error[512];
};

struct rect { int x, y, w, h; };

struct rect key_box(int);
const char *key_label(const struct view *, int, char [2]);
void act(struct view *, enum action);
void type_text(struct view *, const char *);
void point(struct view *, double, double, int);
void draw(struct view *, unsigned char *, int, int);
double scale_for(int, int);
