/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <sys/stat.h>
#include <sys/wait.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "login.h"

#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)

static int protected_dir(int parent, const char *name, int fresh)
{
    int fd = openat(parent, name, DIR_FLAGS);
    if (fd < 0)
        return -1;
    struct stat st;
    if (!fstat(fd, &st)) {
        if (st.st_uid || (st.st_mode & 0022) || (!fresh && (st.st_mode & 0011) != 0011))
            errno = EACCES;
        else if (!fresh || !fchmod(fd, 0711))
            return fd;
    }
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

int open_run(void)
{
    char path[] = RUN_DIR;
    char *rest = path + 1, *part;
    int dir = protected_dir(AT_FDCWD, "/", 0);
    while (dir >= 0 && (part = strsep(&rest, "/"))) {
        int next = protected_dir(dir, part, 0);
        int saved = errno;
        close(dir);
        errno = saved;
        dir = next;
    }
    return dir;
}

int create_seat_dir(int run, const char *name)
{
    if (mkdirat(run, name, 0700))
        return -1;
    int fd = protected_dir(run, name, 1);
    if (fd < 0) {
        int saved = errno;
        unlinkat(run, name, AT_REMOVEDIR);
        errno = saved;
    }
    return fd;
}

struct level {
    struct level *up;
    ino_t parent;
    char name[];
};

static DIR *open_level(int fd, const char *name, dev_t dev, ino_t ino)
{
    int next = openat(fd, name, DIR_FLAGS);
    struct stat st;
    if (next < 0)
        return NULL;
    if (!fstat(next, &st)) {
        if (st.st_dev != dev || st.st_ino != ino || st.st_uid != geteuid())
            errno = EACCES;
        else {
            DIR *dir = fdopendir(next);
            if (dir)
                return dir;
        }
    }
    int saved = errno;
    close(next);
    errno = saved;
    return NULL;
}

static int empty(int fd)
{
    struct stat root;
    if (fstat(fd, &root))
        return -1;
    struct level *level = NULL;
    ino_t ino = root.st_ino;
    DIR *dir = open_level(fd, ".", root.st_dev, ino);
    if (!dir)
        return -1;
    for (;;) {
        int current = dirfd(dir);
        struct stat st;
        errno = 0;
        struct dirent *e = readdir(dir);
        if (!e) {
            if (errno)
                return -1;
            if (!level)
                return closedir(dir);
            DIR *parent = open_level(current, "..", root.st_dev, level->parent);
            if (!parent || closedir(dir) ||
                fstatat(dirfd(parent), level->name, &st, AT_SYMLINK_NOFOLLOW))
                return -1;
            if (st.st_dev != root.st_dev || st.st_ino != ino) {
                errno = EAGAIN;
                return -1;
            }
            if (unlinkat(dirfd(parent), level->name, AT_REMOVEDIR))
                return -1;
            dir = parent;
            ino = level->parent;
            struct level *done = level;
            level = level->up;
            free(done);
            continue;
        }
        const char *name = e->d_name;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        if (fstatat(current, name, &st, AT_SYMLINK_NOFOLLOW))
            return -1;
        if (!S_ISDIR(st.st_mode)) {
            if (unlinkat(current, name, 0))
                return -1;
            continue;
        }
        struct level *next = malloc(sizeof(*next) + strlen(name) + 1);
        if (!next)
            return -1;
        next->up = level;
        next->parent = ino;
        strcpy(next->name, name);
        DIR *sub = open_level(current, name, root.st_dev, st.st_ino);
        if (!sub || closedir(dir))
            return -1;
        dir = sub;
        ino = st.st_ino;
        level = next;
    }
}

int clear_runtime(int fd, const struct user *u)
{
    pid_t child = fork();
    if (child < 0)
        return -1;
    if (!child) {
        isolate_child(fd);
        if (drop(u))
            _exit(EACCES);
        if (empty(fd))
            _exit(errno ? errno : EIO);
        _exit(0);
    }
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    if (WIFEXITED(status) && !WEXITSTATUS(status))
        return 0;
    errno = WIFEXITED(status) ? WEXITSTATUS(status) : EIO;
    return -1;
}

int prepare_runtime(const char *path, const struct user *u)
{
    if (mkdir(path, 0700) && errno != EEXIST)
        return -1;
    int fd = open(path, DIR_FLAGS);
    if (fd < 0)
        return -1;
    if (fchown(fd, u->uid, u->gid) || fchmod(fd, 0700) || clear_runtime(fd, u)) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}
