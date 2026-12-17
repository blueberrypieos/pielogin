/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <mach/mach.h>
#include <sys/ioctl.h>
#include <arpa/inet.h>
#include <bsm/audit_kevents.h>
#include <bsm/libbsm.h>
#include <security/audit/audit_ioctl.h>
#include <libproc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "login.h"

pid_t new_audit(uid_t uid)
{
    auditinfo_addr_t old, info = {
        .ai_auid = uid, .ai_asid = AU_ASSIGN_ASID, .ai_termid.at_type = AU_IPv4
    };
    if (getaudit_addr(&old, sizeof(old)) || setaudit_addr(&info, sizeof(info)) ||
        getaudit_addr(&info, sizeof(info)) || info.ai_asid <= 0 ||
        info.ai_asid == old.ai_asid || info.ai_auid != uid)
        return -1;
    return info.ai_asid;
}

int watch_audit(void)
{
    int fd = open("/dev/auditsessions", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    int on = 1;
    if (fd >= 0 && !ioctl(fd, FIONBIO, &on) && !ioctl(fd, AUDITSDEV_SET_ALLSESSIONS, &on))
        return fd;
    LOG_LIMITED("audit session events: %s\n", strerror(errno));
    if (fd >= 0)
        close(fd);
    return -1;
}

static int session_end(unsigned char *record, size_t length, pid_t session)
{
    tokenstr_t tok;
    if (au_fetch_tok(&tok, record, length) || !tok.len || tok.len > length)
        return -1;
    if (tok.id == AUT_HEADER32) {
        if (tok.tt.hdr32.e_type != AUE_SESSION_END)
            return 0;
    } else if (tok.id == AUT_HEADER32_EX) {
        if (tok.tt.hdr32_ex.e_type != AUE_SESSION_END)
            return 0;
    } else {
        return -1;
    }
    int match = 0;
    for (size_t pos = tok.len; pos < length; pos += tok.len) {
        if (au_fetch_tok(&tok, record + pos, length - pos) || !tok.len || tok.len > length - pos)
            return -1;
        if (tok.id == AUT_SUBJECT32)
            match = tok.tt.subj32.sid == (uint32_t)session;
        if (tok.id == AUT_SUBJECT32_EX)
            match = tok.tt.subj32_ex.sid == (uint32_t)session;
        if (tok.id == AUT_TRAILER)
            return pos + tok.len == length && match;
    }
    return -1;
}

int audit_ended(int *events, pid_t session)
{
    if (*events < 0)
        return 0;
    unsigned char record[MAXAUDITDATA];
    for (int i = 0; i < 128; ++i) {
        size_t used = 0, length = 5;
        while (used < length) {
            ssize_t n = read(*events, record + used, length - used);
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && errno == EAGAIN && !used) {
                uint64_t drops = 0;
                if (ioctl(*events, AUDITSDEV_GET_DROPS, &drops) || !drops)
                    return 0;
                goto failed;
            }
            if (n <= 0)
                goto failed;
            used += n;
            if (used == 5) {
                uint32_t size;
                memcpy(&size, record + 1, sizeof(size));
                length = ntohl(size);
                if (length <= used || length > sizeof(record))
                    goto failed;
            }
        }
        int end = session_end(record, length, session);
        if (end < 0)
            goto failed;
        if (end)
            return 1;
    }
    return 0;
failed:
    LOG_LIMITED("audit session %d event stream interrupted\n", session);
    close(*events);
    *events = -1;
    return 0;
}

static int task_token(pid_t pid, audit_token_t *token)
{
    mach_port_t task = MACH_PORT_NULL;
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
    if (task_name_for_pid(mach_task_self(), pid, &task) != KERN_SUCCESS || task == MACH_PORT_NULL)
        return 0;
    kern_return_t rc = task_info(task, TASK_AUDIT_TOKEN, (task_info_t)token, &count);
    mach_port_deallocate(mach_task_self(), task);
    return rc == KERN_SUCCESS && count == TASK_AUDIT_TOKEN_COUNT &&
        audit_token_to_pid(*token) == pid;
}

int in_audit(pid_t pid, pid_t session)
{
    if (pid <= 1 || pid == getpid() || session <= 0)
        return 0;
    audit_token_t token;
    if (task_token(pid, &token))
        return audit_token_to_asid(token) == session;
    auditpinfo_addr_t info = { .ap_pid = pid };
    if (audit_get_pinfo_addr(&info, sizeof(info)))
        return errno == ESRCH ? 0 : -1;
    if (info.ap_asid != session)
        return 0;
    struct proc_bsdinfo proc;
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &proc, sizeof(proc)) != sizeof(proc))
        return errno == ESRCH ? 0 : -1;
    return 1;
}

static int pid_list(pid_t **out)
{
    int size = proc_listpids(PROC_ALL_PIDS, 0, NULL, 0);
    while (size > 0 && size <= INT_MAX / 2) {
        size *= 2;
        pid_t *pids = malloc(size);
        if (!pids)
            return -1;
        int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, size);
        if (bytes > 0 && bytes < size && bytes % sizeof(pid_t) == 0) {
            *out = pids;
            return bytes / sizeof(pid_t);
        }
        free(pids);
        if (bytes < size)
            return -1;
    }
    return -1;
}

pid_t audit_member(pid_t session, pid_t held)
{
    pid_t *previous = NULL;
    int last = -1;
    for (int pass = 0; pass < 8; ++pass) {
        pid_t *pids;
        int count = pid_list(&pids);
        if (count < 0) {
            last = -1;
            continue;
        }
        int stable = count == last && !memcmp(previous, pids, count * sizeof(pid_t));
        free(previous);
        int complete = 1;
        for (int i = 0; i < count; ++i) {
            if (pids[i] == held)
                continue;
            int member = in_audit(pids[i], session);
            if (member < 0)
                complete = 0;
            if (member > 0) {
                pid_t pid = pids[i];
                free(pids);
                return pid;
            }
        }
        if (stable && complete) {
            free(pids);
            return 0;
        }
        previous = pids;
        last = complete ? count : -1;
    }
    free(previous);
    return -1;
}

void signal_audit(pid_t session, int sig)
{
    if (session <= 0)
        return;
    pid_t *pids;
    int count = pid_list(&pids);
    if (count < 0)
        return;
    for (int i = 0; i < count; ++i) {
        audit_token_t token;
        if (pids[i] <= 1 || pids[i] == getpid() || !task_token(pids[i], &token) ||
            audit_token_to_asid(token) != session)
            continue;
        int rc = proc_signal_with_audittoken(&token, sig);
        if (rc && rc != ESRCH)
            LOG_LIMITED("signal %d to pid %d failed (%d)\n", sig, pids[i], rc);
    }
    free(pids);
}
