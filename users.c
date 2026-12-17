/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <sys/stat.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "login.h"

static int copy_user(const struct passwd *p, struct user *u)
{
    if (!p || !p->pw_name || !*p->pw_name || !p->pw_dir || !p->pw_shell ||
        strlen(p->pw_name) >= NAME_SIZE || strpbrk(p->pw_name, "\r\n") ||
        strlen(p->pw_dir) >= PATH_MAX || strlen(p->pw_shell) >= PATH_MAX)
        return -1;
    *u = (struct user){ .uid = p->pw_uid, .gid = p->pw_gid };
    strcpy(u->id.name, p->pw_name);
    strcpy(u->home, p->pw_dir);
    strcpy(u->shell, p->pw_shell);
    const char *real = p->pw_gecos ? p->pw_gecos : "";
    size_t n = strcspn(real, ",");
    if (n && n < NAME_SIZE)
        memcpy(u->id.real, real, n);
    else
        strcpy(u->id.real, u->id.name);
    return 0;
}

int greeter_user(struct user *u)
{
    return copy_user(getpwnam("_greeter"), u) || u->uid != GREETER_ID ||
        u->gid != GREETER_ID || strcmp(u->id.name, "_greeter") ||
        strcmp(u->home, "/var/empty") || strcmp(u->shell, "/usr/bin/false");
}

int eligible(const struct passwd *p, struct user *u)
{
    if (p->pw_uid < 501 || p->pw_uid > INT_MAX || copy_user(p, u) ||
        u->home[0] != '/')
        return 0;
    setusershell();
    const char *s;
    while ((s = getusershell()) != NULL && strcmp(s, u->shell))
        continue;
    int listed = s != NULL;
    endusershell();
    if (!listed)
        return 0;
    struct stat st;
    if (stat(u->home, &st))
        return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

int load_users(struct users *users)
{
    *users = (struct users){0};
    setpwent();
    for (;;) {
        errno = 0;
        struct passwd *p = getpwent();
        if (!p) {
            if (errno && errno != ENOENT)
                goto fail;
            break;
        }
        struct user u;
        int status = eligible(p, &u);
        if (status < 0)
            goto fail;
        if (!status)
            continue;
        struct user *next = realloc(users->list, (users->count + 1) * sizeof(u));
        if (!next)
            goto fail;
        users->list = next;
        next[users->count++] = u;
    }
    endpwent();
    size_t accepted = 0;
    for (size_t i = 0; i < users->count; ++i) {
        struct auth *a;
        int accepted_user = account(&users->list[i], &a);
        if (accepted_user < 0)
            goto discard;
        if (accepted_user) {
            end_session(a);
            users->list[accepted++] = users->list[i];
        }
    }
    users->count = accepted;
    return 0;
fail:
    endpwent();
discard:
    free(users->list);
    *users = (struct users){0};
    return -1;
}

int same_user(const struct user *a, const struct user *b)
{
    return a->uid == b->uid && a->gid == b->gid &&
        !strcmp(a->id.name, b->id.name) && !strcmp(a->id.real, b->id.real) &&
        !strcmp(a->home, b->home) && !strcmp(a->shell, b->shell);
}

int current_user(const struct user *u)
{
    struct user current;
    struct passwd *p = getpwnam(u->id.name);
    return p && eligible(p, &current) == 1 && same_user(u, &current);
}

int users_changed(const struct users *users)
{
    struct users next;
    if (load_users(&next))
        return 0;
    int changed = next.count != users->count;
    for (size_t i = 0; !changed && i < users->count; ++i)
        changed = !same_user(&users->list[i], &next.list[i]);
    free(next.list);
    return changed;
}

int list_for_video(const struct users *users)
{
    for (size_t i = 0; i < users->count; ++i)
        if (puts(users->list[i].id.name) == EOF)
            return 1;
    return fflush(stdout) != 0;
}
