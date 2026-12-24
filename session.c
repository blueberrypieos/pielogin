/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "login.h"

#define SEAT_FILE "seatd.sock"

struct session {
    pid_t leader, audit, seat;
    int run, seat_dir, runtime, listener, gate, clear_required, recorded;
    int events, audit_done;
    char path[64], locale[LOCALE_SIZE], seat_name[32], socket[sizeof(((struct sockaddr_un *)0)->sun_path)];
    const struct user *user;
    const char *config;
};

int drop(const struct user *u)
{
    if (u->uid == 0 || initgroups(u->id.name, u->gid) || setgid(u->gid) ||
        setuid(u->uid))
        return -1;
    if (setuid(0) != -1 || errno != EPERM)
        return -1;
    if (getuid() != u->uid || geteuid() != u->uid ||
        getgid() != u->gid || getegid() != u->gid)
        return -1;
    return 0;
}

static void reset_signals(void)
{
    sigset_t empty;
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    sigemptyset(&empty);
    if (sigprocmask(SIG_SETMASK, &empty, NULL))
        _exit(1);
}

static void redirect_stdio(void)
{
    int fd = open("/dev/null", O_RDWR);
    if (fd < 0)
        _exit(1);
    for (int i = STDIN_FILENO; i <= STDERR_FILENO; ++i)
        if (dup2(fd, i) < 0)
            _exit(1);
    if (fd > STDERR_FILENO)
        close(fd);
}

static void close_extra(int keep)
{
    long max = sysconf(_SC_OPEN_MAX);
    if (max < 0)
        _exit(1);
    for (int fd = 3; fd < max; ++fd)
        if (fd != keep)
            close(fd);
}

void isolate_child(int keep)
{
    reset_signals();
    redirect_stdio();
    close_extra(keep);
}

static void leader(struct session *s, int report, int gate)
{
    const struct user *u = s->user;
    reset_signals();
    pid_t audit = new_audit(u->uid);
    if (audit <= 0 || write(report, &audit, sizeof(audit)) != sizeof(audit))
        _exit(1);
    close(report);
    if (read(gate, s->socket, sizeof(s->socket)) != sizeof(s->socket))
        _exit(1);
    close(gate);
    redirect_stdio();
    if (setsid() < 0 || setlogin(u->id.name) || drop(u))
        _exit(1);
    char home[PATH_MAX + 6], user[NAME_SIZE + 6], logname[NAME_SIZE + 9];
    char shell[PATH_MAX + 7], locale[LOCALE_SIZE + 5], runtime[96], socket[sizeof("SEATD_SOCK=") + sizeof(s->socket)];
    snprintf(home, sizeof(home), "HOME=%s", u->home);
    snprintf(user, sizeof(user), "USER=%s", u->id.name);
    snprintf(logname, sizeof(logname), "LOGNAME=%s", u->id.name);
    snprintf(shell, sizeof(shell), "SHELL=%s", u->shell);
    snprintf(locale, sizeof(locale), "LANG=%s", s->locale);
    snprintf(runtime, sizeof(runtime), "XDG_RUNTIME_DIR=%s", s->path);
    snprintf(socket, sizeof(socket), "SEATD_SOCK=%s", s->socket);
    char *env[] = { home, user, logname, shell, "PATH=/usr/bin:/bin:/usr/sbin:/sbin",
                    locale, runtime, "LIBSEAT_BACKEND=seatd", socket, NULL };
    char config[sizeof("--config=") + sizeof(GREETER_CONF GREETER_DEFAULT)];
    snprintf(config, sizeof(config), "--config=%s", s->config);
    char *args[] = { "/usr/bin/pie-weston", "--shell=kiosk-shell.so", config, NULL };
    if (s->listener < 0)
        args[1] = NULL;
    if (chdir(u->home))
        _exit(1);
    close_extra(-1);
    execve(args[0], args, env);
    _exit(1);
}

static int ready(int fd, void *buf, size_t len)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    return !stopping && poll(&p, 1, 10000) > 0 && read(fd, buf, len) == (ssize_t)len;
}

static int start_leader(struct session *s)
{
    int report[2], gate[2];
    if (pipe(report))
        return -1;
    if (pipe(gate)) {
        close(report[0]);
        close(report[1]);
        return -1;
    }
    s->leader = fork();
    if (!s->leader) {
        close(report[0]);
        close(gate[1]);
        leader(s, report[1], gate[0]);
    }
    close(report[1]);
    close(gate[0]);
    s->gate = gate[1];
    pid_t audit;
    int ok = s->leader > 0 && ready(report[0], &audit, sizeof(audit)) && audit > 0;
    close(report[0]);
    if (!ok)
        return -1;
    s->audit = audit;
    return 0;
}

static int start_seat(struct session *s)
{
    int pipefd[2];
    if (pipe(pipefd))
        return -1;
    s->seat = fork();
    if (!s->seat) {
        close(pipefd[0]);
        if (pipefd[1] <= STDERR_FILENO) {
            pipefd[1] = fcntl(pipefd[1], F_DUPFD, STDERR_FILENO + 1);
            if (pipefd[1] < 0)
                _exit(1);
        }
        isolate_child(pipefd[1]);
        char pid[32], notify[32];
        snprintf(pid, sizeof(pid), "%d", s->leader);
        snprintf(notify, sizeof(notify), "%d", pipefd[1]);
        execl("/usr/sbin/seatd", "seatd", "-u", s->user->id.name,
              "-s", s->socket, "-n", notify, "-p", pid, "-l", "info", (char *)NULL);
        _exit(1);
    }
    close(pipefd[1]);
    char byte;
    int ok = s->seat > 0 && ready(pipefd[0], &byte, 1) && byte == '\n';
    close(pipefd[0]);
    return ok ? 0 : -1;
}

static int ended(pid_t pid)
{
    siginfo_t info = {0};
    while (waitid(P_PID, pid, &info, WEXITED | WNOHANG | WNOWAIT))
        if (errno != EINTR)
            return 1;
    return info.si_pid == pid;
}

static int exited(pid_t *child)
{
    if (*child <= 0)
        return 1;
    int status;
    pid_t rc;
    do {
        rc = waitpid(*child, &status, WNOHANG);
    } while (rc < 0 && errno == EINTR);
    if (!rc)
        return 0;
    if (rc < 0 || status)
        LOG_LIMITED("child %d ended, status %d\n", *child, rc < 0 ? -1 : status);
    *child = 0;
    return 1;
}

static void stop_child(pid_t child)
{
    if (child <= 0 || ended(child))
        return;
    kill(child, SIGTERM);
    int64_t end = millis() + 2000;
    while (!ended(child) && millis() < end)
        pause_ms(50);
    if (!ended(child)) {
        siginfo_t info;
        kill(child, SIGKILL);
        while (waitid(P_PID, child, &info, WEXITED | WNOWAIT) && errno == EINTR)
            continue;
    }
}

static void force_stop(pid_t audit)
{
    signal_audit(audit, SIGSTOP);
    signal_audit(audit, SIGKILL);
}

static int remove_record(void)
{
    if (unlink(SESSION_FILE) && errno != ENOENT) {
        LOG_LIMITED("remove session record: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

/* SESSION_USER names the user who is logged in, for services that serve only that user. */
static const char fresh_user[] = SESSION_USER ".new";
static int stale_user;

static void withdraw_user(void)
{
    const char *names[] = { SESSION_USER, fresh_user };
    stale_user = 0;
    for (int i = 0; i < 2; ++i)
        if (unlink(names[i]) && errno != ENOENT) {
            stale_user = 1;
            LOG_LIMITED("remove session user: %s\n", strerror(errno));
        }
}

static void publish_user(uid_t uid)
{
    int fd = open(fresh_user, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0) {
        int failed = dprintf(fd, "%u\n", (unsigned)uid) < 0 || fchmod(fd, 0644);
        if (!close(fd) && !failed && !rename(fresh_user, SESSION_USER)) {
            stale_user = 0;
            return;
        }
    }
    LOG_LIMITED("write session user: %s\n", strerror(errno));
    withdraw_user();
}

static int clear_record(pid_t audit, pid_t pending, int display)
{
    int64_t force = millis() + 5000;
    int blocked = 0;
    for (;;) {
        if (pending && (!display || stopping))
            exited(&pending);
        pid_t pid = audit > 0 ? audit_member(audit, pending) : 0;
        if (pid < 0)
            LOG_LIMITED("audit session %d process list unstable\n", audit);
        else
            blocked = pid > 0;
        if (!blocked && (!display || stopping))
            return audit > 0 ? remove_record() : 0;
        if (stopping)
            return -1;
        if (pid > 0)
            LOG_LIMITED("login blocked by audit session %d pid %d\n", audit, pid);
        if (blocked) {
            if (millis() < force)
                signal_audit(audit, SIGTERM);
            else
                force_stop(audit);
        }
        pause_ms(1000);
        if (display && !stopping)
            display = display_authorize(0);
    }
}

int previous_session(void)
{
    withdraw_user();
    int display = display_authorize(0);
    int fd = open(SESSION_FILE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT)
            return display;
        LOG_LIMITED("open session record: %s\n", strerror(errno));
        return -1;
    }
    pid_t audit;
    ssize_t n = read(fd, &audit, sizeof(audit));
    if (n < 0)
        LOG_LIMITED("read session record: %s\n", strerror(errno));
    close(fd);
    if (n < 0)
        return -1;
    if (n != sizeof(audit) || audit <= 0)
        return remove_record() || display;
    return clear_record(audit, 0, display);
}

static int record_session(struct session *s)
{
    if (in_audit(s->leader, s->audit) != 1)
        return -1;
    int fd = open(SESSION_FILE, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    int failed = write(fd, &s->audit, sizeof(s->audit)) != sizeof(s->audit);
    if (close(fd) || failed) {
        unlink(SESSION_FILE);
        return -1;
    }
    s->recorded = 1;
    return 0;
}

static int start(struct session *s, int greeter)
{
    if (start_leader(s)) {
        LOG_LIMITED("audit session startup failed\n");
        return -1;
    }
    snprintf(s->seat_name, sizeof(s->seat_name), "pie-login-seat-%d", s->audit);
    snprintf(s->socket, sizeof(s->socket), RUN_DIR "/%s/" SEAT_FILE, s->seat_name);
    s->seat_dir = create_seat_dir(s->run, s->seat_name);
    if (s->seat_dir < 0) {
        LOG_LIMITED("seatd socket directory: %s\n", strerror(errno));
        return -1;
    }
    s->runtime = prepare_runtime(s->path, s->user);
    if (s->runtime < 0) {
        LOG_LIMITED("runtime directory: %s\n", strerror(errno));
        return -1;
    }
    if (start_seat(s) || stopping || exited(&s->seat)) {
        LOG_LIMITED("seatd startup failed\n");
        return -1;
    }
    s->clear_required = 1;
    int rc = display_authorize(s->leader);
    if (rc) {
        LOG_LIMITED("display authorization failed (%d)\n", rc);
        return -1;
    }
    if (record_session(s)) {
        LOG_LIMITED("audit session registration failed\n");
        return -1;
    }
    s->events = watch_audit();
    if (!greeter && !stopping)
        publish_user(s->user->uid);
    if (stopping || write(s->gate, s->socket, sizeof(s->socket)) != sizeof(s->socket))
        return -1;
    close(s->gate);
    s->gate = -1;
    return 0;
}

static void stop_audit(struct session *s, int pending)
{
    int64_t force = millis() + 5000;
    signal_audit(s->audit, SIGTERM);
    for (;;) {
        if (!pending)
            exited(&s->leader);
        if (s->audit_done || audit_ended(&s->events, s->audit))
            return;
        pid_t held = pending && ended(s->leader) ? s->leader : 0;
        if ((s->events < 0 || pending) && audit_member(s->audit, held) == 0)
            return;
        int64_t now = millis();
        if (now >= force + 5000)
            return;
        if (now >= force)
            force_stop(s->audit);
        pause_ms(100);
    }
}

static pid_t finish(struct session *s)
{
    withdraw_user();
    if (s->gate >= 0)
        close(s->gate);
    if (s->listener >= 0) {
        close(s->listener);
        unlink(LOGIN_SOCKET);
    }
    int pending = s->clear_required && display_authorize(0);
    if (s->audit > 0)
        stop_audit(s, pending);
    if (s->events >= 0)
        close(s->events);
    stop_child(s->leader);
    if (!pending)
        exited(&s->leader);
    stop_child(s->seat);
    exited(&s->seat);
    if (s->seat_dir >= 0) {
        if (unlinkat(s->seat_dir, SEAT_FILE, 0) && errno != ENOENT)
            LOG_LIMITED("seatd socket cleanup: %s\n", strerror(errno));
        close(s->seat_dir);
        if (unlinkat(s->run, s->seat_name, AT_REMOVEDIR))
            LOG_LIMITED("seatd directory cleanup: %s\n", strerror(errno));
    }
    if (s->run >= 0)
        close(s->run);
    if (s->runtime >= 0) {
        if (clear_runtime(s->runtime, s->user))
            LOG_LIMITED("runtime cleanup: %s\n", strerror(errno));
        close(s->runtime);
    }
    return pending ? s->leader : 0;
}

void complete_session(struct session_result result)
{
    int display = 0;
    if (result.pending && !stopping) {
        LOG_LIMITED("retrying display authorization cleanup\n");
        display = display_authorize(0);
    }
    if ((result.audit || result.pending) && clear_record(result.audit, result.pending, display)) {
        while (!stopping && previous_session())
            pause_ms(1000);
    }
    if (result.delay && !stopping) {
        LOG_LIMITED("five short sessions, pausing for 30 seconds\n");
        pause_ms(result.delay * 1000);
    }
}

int throttle(unsigned *quick, int64_t duration)
{
    *quick = duration < 10000 ? *quick + 1 : 0;
    if (*quick < 5)
        return 0;
    *quick = 0;
    return 30;
}

struct session_result run_session(const struct user *u, const struct users *users,
                                  struct selection *chosen)
{
    static unsigned quick;
    struct session s = { .user = u, .run = open_run(), .seat_dir = -1,
                         .runtime = -1, .listener = -1, .gate = -1, .events = -1 };
    snprintf(s.path, sizeof(s.path), "/var/run/user/%u", (unsigned)u->uid);
    session_locale(s.locale);
    s.config = users ? greeter_config() : GREETER_DEFAULT;
    withdraw_user();
    int64_t begin = millis();
    int64_t refresh = begin + 5000;
    int rc = -1;
    if (s.run < 0) {
        LOG_LIMITED("check " RUN_DIR ": %s\n", strerror(errno));
        goto done;
    }
    if (users && (s.listener = listen_greeter()) < 0)
        goto done;
    if (start(&s, users != NULL))
        goto done;
    fprintf(stderr, "pie-login: uid %u leader %d audit %d\n", (unsigned)u->uid, s.leader, s.audit);
    rc = 0;
    while (!stopping && !ended(s.leader) && !exited(&s.seat)) {
        if (stale_user)
            withdraw_user();
        if (audit_ended(&s.events, s.audit)) {
            s.audit_done = 1;
            break;
        }
        if (users && millis() >= refresh) {
            if (manager_changed() || users_changed(users))
                break;
            refresh = millis() + 5000;
        }
        struct pollfd p = { .fd = s.listener, .events = POLLIN };
        int n = poll(&p, s.listener >= 0 ? 1 : 0, 200);
        if (n < 0 && errno != EINTR)
            break;
        if (n > 0 && (p.revents & POLLIN)) {
            int fd = accept(s.listener, NULL, NULL);
            if (fd >= 0) {
                if (greet(fd, users, chosen))
                    refresh = 0;
                close(fd);
                if (chosen->auth)
                    break;
            }
        }
    }
done:
    if (rc)
        LOG_LIMITED("session startup failed\n");
    int delay = throttle(&quick, millis() - begin);
    return (struct session_result){ .pending = finish(&s), .delay = delay,
                                    .audit = s.recorded ? s.audit : 0 };
}
