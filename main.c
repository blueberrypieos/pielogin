/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <sys/resource.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "login.h"

volatile sig_atomic_t stopping;
static const char manager[] = "/usr/libexec/pie-login";
static struct stat running;

int manager_changed(void)
{
    struct stat installed;
    return !stat(manager, &installed) && (installed.st_dev != running.st_dev ||
                                         installed.st_ino != running.st_ino);
}

static void stop(int sig)
{
    stopping = sig;
}

int64_t millis(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        abort();
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void pause_ms(int ms)
{
    struct timespec delay = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&delay, NULL);
}

static int runtime_base(void)
{
    struct stat st;
    int run = open_run();
    if (run < 0) {
        perror("pie-login: check " RUN_DIR);
        return -1;
    }
    if (mkdirat(run, "user", 0755) && errno != EEXIST) {
        close(run);
        return -1;
    }
    int fd = openat(run, "user", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(run);
    if (fd < 0)
        return -1;
    int failed = fstat(fd, &st) || st.st_uid || (st.st_mode & 0022) ||
        (!(st.st_mode & S_IXOTH) && fchmod(fd, 0755));
    close(fd);
    return failed ? -1 : 0;
}

static int open_setting(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid || (st.st_mode & 0022)) {
        close(fd);
        errno = EPERM;
        return -1;
    }
    return fd;
}

const char *greeter_config(void)
{
    int fd = open_setting(GREETER_CONF);
    if (fd < 0) {
        if (errno != ENOENT)
            LOG_LIMITED("ignoring unsafe " GREETER_CONF "\n");
        return GREETER_DEFAULT;
    }
    struct stat st;
    int readable = !fstat(fd, &st) && (st.st_mode & S_IROTH);
    close(fd);
    if (!readable)
        LOG_LIMITED("ignoring unreadable " GREETER_CONF "\n");
    return readable ? GREETER_CONF : GREETER_DEFAULT;
}

static int read_setting(const char *path, const char *prefix, char *value, size_t max)
{
    int fd = open_setting(path);
    if (fd < 0)
        return errno == ENOENT ? 0 : -1;
    FILE *file = fdopen(fd, "r");
    if (!file) {
        close(fd);
        return -1;
    }
    size_t key = strlen(prefix);
    char *line = NULL;
    size_t size = 0;
    int found = 0;
    ssize_t n;
    while ((n = getline(&line, &size, file)) >= 0) {
        if (n && line[n - 1] == '\n')
            line[--n] = 0;
        if (!n || line[0] == '#')
            continue;
        if (found || (size_t)n <= key || (size_t)n >= key + max ||
            memchr(line, 0, n) || strncmp(line, prefix, key))
            break;
        strcpy(value, line + key);
        found = 1;
    }
    free(line);
    int failed = n >= 0 || !feof(file) || ferror(file);
    return fclose(file) || failed ? -1 : found;
}

static int locale_name(const char *name)
{
    static const char other[] = "_.@-";
    if (*name == '.' || *name == '-')
        return 0;
    for (; *name; ++name)
        if (!(*name >= 'a' && *name <= 'z') && !(*name >= 'A' && *name <= 'Z') &&
            !(*name >= '0' && *name <= '9') && !strchr(other, *name))
            return 0;
    return 1;
}

void session_locale(char name[LOCALE_SIZE])
{
    char path[sizeof(LOCALE_DIR "//LC_CTYPE") + LOCALE_SIZE];
    int found = read_setting(LOCALE_CONF, "LANG=", name, LOCALE_SIZE);
    if (found == 1 && locale_name(name)) {
        if (!strcmp(name, "C") || !strcmp(name, "POSIX"))
            return;
        snprintf(path, sizeof(path), LOCALE_DIR "/%s/LC_CTYPE", name);
        if (!access(path, R_OK))
            return;
    }
    if (found)
        LOG_LIMITED("ignoring " LOCALE_CONF ", using C.UTF-8\n");
    strcpy(name, "C.UTF-8");
}

static const struct user *autologin(const struct users *users)
{
    char name[NAME_SIZE];
    int found = read_setting(LOGIN_CONF, "autologin=", name, sizeof(name));
    if (found < 0)
        LOG_LIMITED("ignoring unsafe or invalid " LOGIN_CONF "\n");
    if (found != 1)
        return NULL;
    for (size_t i = 0; i < users->count; ++i) {
        const struct user *u = &users->list[i];
        if (!strcmp(name, u->id.name) && current_user(u))
            return u;
    }
    return NULL;
}

static void login_cycle(const struct users *users)
{
    struct selection chosen = { .user = autologin(users) };
    struct session_result result = {0};
    if (!chosen.user || account(chosen.user, &chosen.auth) != 1) {
        chosen.user = NULL;
        struct user greeter;
        if (greeter_user(&greeter)) {
            LOG_LIMITED("check the _greeter account\n");
            pause_ms(5000);
            return;
        }
        complete_session(run_session(&greeter, users, &chosen));
    }
    if (chosen.auth && !stopping && !manager_changed()) {
        if (open_session(chosen.auth))
            pause_ms(1000);
        else
            result = run_session(chosen.user, NULL, NULL);
    }
    end_session(chosen.auth);
    complete_session(result);
}

int main(int argc, char **argv)
{
    struct users users;
    if (argc == 2 && !strcmp(argv[1], "--list-users")) {
        if (load_users(&users))
            return 1;
        int rc = list_for_video(&users);
        free(users.list);
        return rc;
    }
    if (argc != 1) {
        fputs("usage: pie-login [--list-users]\n", stderr);
        return 64;
    }
    if (getuid() || geteuid()) {
        fputs("pie-login: run as root\n", stderr);
        return 1;
    }
    struct sigaction sa = { .sa_handler = stop };
    sigemptyset(&sa.sa_mask);
    sigset_t stops;
    sigemptyset(&stops);
    sigaddset(&stops, SIGTERM);
    sigaddset(&stops, SIGINT);
    if (sigaction(SIGTERM, &sa, NULL) || sigaction(SIGINT, &sa, NULL) ||
        sigprocmask(SIG_UNBLOCK, &stops, NULL))
        return 1;
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_IGN);
    struct rlimit limit;
    if (getrlimit(RLIMIT_CORE, &limit))
        return 1;
    limit.rlim_cur = 0;
    if (stat(manager, &running) || setrlimit(RLIMIT_CORE, &limit) || runtime_base()) {
        fputs("pie-login: initialization failed\n", stderr);
        return 1;
    }
    umask(077);
    fputs("pie-login: waiting for the display service\n", stderr);
    while (!stopping && previous_session())
        pause_ms(1000);
    while (!stopping) {
        if (manager_changed()) {
            if (sigprocmask(SIG_BLOCK, &stops, NULL))
                return 1;
            if (stopping)
                break;
            execl(manager, manager, (char *)NULL);
            perror("pie-login: restart");
            return 1;
        }
        if (load_users(&users) || !users.count) {
            LOG_LIMITED("waiting for a login user\n");
            pause_ms(5000);
        } else {
            login_cycle(&users);
        }
        free(users.list);
    }
    return 0;
}
