/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <pie/gpud_display.h>
#include "login.h"

int display_authorize(pid_t pid)
{
    return gpud_display_authorize(pid);
}
