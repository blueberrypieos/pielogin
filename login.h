/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#pragma once
#include <sys/types.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include "wire.h"

#define RUN_DIR "/private/var/run"
#define SESSION_FILE "/var/run/user/.pie-login"
#define SESSION_USER "/var/run/user/.session-user"
#define LOGIN_CONF "/etc/pie/login.conf"
#define LOCALE_CONF "/etc/pie/locale.conf"
#define LOCALE_DIR "/usr/share/locale"
#define LOCALE_SIZE 64
#define GREETER_CONF "/etc/pie/greeter-weston.ini"
#define GREETER_DEFAULT "/usr/share/pie-login/greeter-weston.ini"

#define LOG_LIMITED(...) do { \
    static int64_t next_log; \
    int64_t now_ms = millis(); \
    if (now_ms >= next_log) { \
        fprintf(stderr, "pie-login: " __VA_ARGS__); \
        next_log = now_ms + 60000; \
    } \
} while (0)

struct user {
    struct identity id;
    uid_t uid;
    gid_t gid;
    char home[PATH_MAX], shell[PATH_MAX];
};

struct users {
    struct user *list;
    size_t count;
};

struct auth;
struct selection {
    const struct user *user;
    struct auth *auth;
};

struct session_result {
    pid_t pending, audit;
    int delay;
};

extern volatile sig_atomic_t stopping;
int manager_changed(void);
void session_locale(char [LOCALE_SIZE]);
const char *greeter_config(void);
int eligible(const struct passwd *, struct user *);
int load_users(struct users *);
int same_user(const struct user *, const struct user *);
int current_user(const struct user *);
int users_changed(const struct users *);
int greeter_user(struct user *);
int list_for_video(const struct users *);
int account(const struct user *, struct auth **);
int open_session(struct auth *);
void end_session(struct auth *);
int greet(int, const struct users *, struct selection *);

int open_run(void);
int create_seat_dir(int, const char *);
int prepare_runtime(const char *, const struct user *);
int clear_runtime(int, const struct user *);
pid_t new_audit(uid_t);
int watch_audit(void);
int audit_ended(int *, pid_t);
int in_audit(pid_t, pid_t);
pid_t audit_member(pid_t, pid_t);
void signal_audit(pid_t, int);
int display_authorize(pid_t);
int drop(const struct user *);
void isolate_child(int);
int64_t millis(void);
void pause_ms(int);
int throttle(unsigned *, int64_t);
int previous_session(void);
struct session_result run_session(const struct user *, const struct users *, struct selection *);
void complete_session(struct session_result);
