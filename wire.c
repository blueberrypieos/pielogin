/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "wire.h"

void wipe(void *p, size_t n)
{
    volatile unsigned char *b = p;
    while (n--)
        *b++ = 0;
}

int peer_is(int fd, uid_t expected)
{
    uid_t uid;
    gid_t gid;
    return getpeereid(fd, &uid, &gid) == 0 && uid == expected;
}

static int transfer(int fd, void *data, size_t len, int sending)
{
    struct pollfd p = { .fd = fd, .events = sending ? POLLOUT : POLLIN };
    struct timespec start, now;
    char *bytes = data;
    if (clock_gettime(CLOCK_MONOTONIC, &start))
        return -1;
    while (len) {
        if (clock_gettime(CLOCK_MONOTONIC, &now))
            return -1;
        int left = 5000 - (now.tv_sec - start.tv_sec) * 1000
            - (now.tv_nsec - start.tv_nsec) / 1000000;
        if (left <= 0 || poll(&p, 1, left) <= 0)
            return -1;
        ssize_t n = sending ? send(fd, bytes, len, MSG_DONTWAIT)
                            : recv(fd, bytes, len, MSG_DONTWAIT);
        if (n <= 0)
            return -1;
        bytes += n;
        len -= n;
    }
    return 0;
}

int receive_all(int fd, void *data, size_t len)
{
    return transfer(fd, data, len, 0);
}

int send_all(int fd, const void *data, size_t len)
{
    return transfer(fd, (void *)data, len, 1);
}

static int field(const char *s, size_t n)
{
    size_t i = strnlen(s, n);
    if (i == n)
        return 0;
    while (++i < n)
        if (s[i])
            return 0;
    return 1;
}

int receive_request(int fd, struct request *req)
{
    if (!peer_is(fd, GREETER_ID) || receive_all(fd, req, sizeof(*req)) ||
        !field(req->user, sizeof(req->user)) || !field(req->password, sizeof(req->password)))
        return -1;
    if (req->op == LIST)
        return req->user[0] || req->password[0] ? -1 : 0;
    if (!req->user[0] || (req->op == PICK && req->password[0]))
        return -1;
    return req->op == PICK || req->op == LOGIN ? 0 : -1;
}

static const struct sockaddr_un address = { .sun_family = AF_UNIX, .sun_path = LOGIN_SOCKET };

int listen_greeter(void)
{
    if (mkdir(LOGIN_DIR, 0750) && errno != EEXIST)
        return -1;
    int dir = open(LOGIN_DIR, O_DIRECTORY | O_NOFOLLOW | O_RDONLY);
    if (dir < 0)
        return -1;
    int rc = fchown(dir, 0, GREETER_ID) || fchmod(dir, 0750);
    close(dir);
    if (rc || (unlink(LOGIN_SOCKET) && errno != ENOENT))
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) ||
        bind(fd, (const struct sockaddr *)&address, sizeof(address)) ||
        chown(LOGIN_SOCKET, 0, GREETER_ID) || chmod(LOGIN_SOCKET, 0660) || listen(fd, 4)) {
        close(fd);
        unlink(LOGIN_SOCKET);
        return -1;
    }
    return fd;
}

int exchange(struct request *req, struct reply *answer, struct identity **users)
{
    int rc = -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        goto out;
    if (connect(fd, (const struct sockaddr *)&address, sizeof(address)) ||
        !peer_is(fd, 0) || send_all(fd, req, sizeof(*req)))
        goto out;
    wipe(req->password, sizeof(req->password));
    if (receive_all(fd, answer, sizeof(*answer)) ||
        !field(answer->message, sizeof(answer->message)))
        goto out;
    if (users) {
        if (answer->status != OK || !answer->count)
            goto out;
        *users = calloc(answer->count, sizeof(**users));
        if (!*users || receive_all(fd, *users, answer->count * sizeof(**users))) {
            free(*users);
            *users = NULL;
            goto out;
        }
    }
    rc = 0;
out:
    wipe(req, sizeof(*req));
    if (fd >= 0)
        close(fd);
    return rc;
}
