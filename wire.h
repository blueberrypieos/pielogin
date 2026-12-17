/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#pragma once
#include <sys/types.h>
#include <stdint.h>
#include <stddef.h>

#define GREETER_ID 92
#define LOGIN_DIR "/var/run/pie-login"
#define LOGIN_SOCKET LOGIN_DIR "/greeter.sock"
#define NAME_SIZE 256
#define PASS_SIZE 512

struct identity {
    char name[NAME_SIZE], real[NAME_SIZE];
};

enum operation { LIST = 1, PICK, LOGIN };
struct request {
    uint32_t op;
    char user[NAME_SIZE], password[PASS_SIZE];
};

enum status { ERROR = 1, PROMPT, OK };
struct reply {
    uint32_t status, count;
    char message[512];
};

void wipe(void *, size_t);
int peer_is(int, uid_t);
int receive_all(int, void *, size_t);
int send_all(int, const void *, size_t);
int receive_request(int, struct request *);
int listen_greeter(void);
int exchange(struct request *, struct reply *, struct identity **);
