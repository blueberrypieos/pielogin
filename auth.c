/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The Blueberry Pie OS Authors */
#include <security/pam_appl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "login.h"

struct auth {
    pam_handle_t *pam;
    struct pam_conv conv;
    const char *name, *password;
    int prompted, established, opened;
    char error[512];
};

static int converse(int n, const struct pam_message **msgs,
                    struct pam_response **out, void *data)
{
    struct auth *a = data;
    if (!out || !msgs || n < 1 || n > PAM_MAX_NUM_MSG)
        return PAM_CONV_ERR;
    *out = NULL;
    struct pam_response *r = calloc(n, sizeof(*r));
    if (!r)
        return PAM_BUF_ERR;
    for (int i = 0; i < n; ++i) {
        if (!msgs[i])
            goto fail;
        switch (msgs[i]->msg_style) {
        case PAM_PROMPT_ECHO_OFF:
            a->prompted = 1;
            if (!a->password || !(r[i].resp = strdup(a->password)))
                goto fail;
            break;
        case PAM_PROMPT_ECHO_ON:
            if (!(r[i].resp = strdup(a->name)))
                goto fail;
            break;
        case PAM_ERROR_MSG:
            if (msgs[i]->msg)
                snprintf(a->error, sizeof(a->error), "%s", msgs[i]->msg);
            break;
        case PAM_TEXT_INFO:
            break;
        default:
            goto fail;
        }
    }
    *out = r;
    return PAM_SUCCESS;
fail:
    for (int i = 0; i < n; ++i) {
        if (r[i].resp) {
            wipe(r[i].resp, strlen(r[i].resp));
            free(r[i].resp);
        }
    }
    free(r);
    return PAM_CONV_ERR;
}

static struct auth *authenticate(const struct user *u, const char *password,
                                 struct reply *answer, int *status)
{
    *status = PAM_BUF_ERR;
    struct auth *a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    a->name = u->id.name;
    a->password = password;
    a->conv = (struct pam_conv){ converse, a };
    int rc = pam_start("pie-login", a->name, &a->conv, &a->pam);
    if (rc == PAM_SUCCESS)
        rc = pam_set_item(a->pam, PAM_TTY, "console");
    if (rc == PAM_SUCCESS && answer)
        rc = pam_authenticate(a->pam, 0);
    a->password = NULL;
    if (rc == PAM_SUCCESS && answer) {
        rc = pam_set_item(a->pam, PAM_AUTHTOK, NULL);
        if (rc == PAM_SUCCESS && !a->prompted)
            rc = PAM_AUTH_ERR;
    }
    if (rc == PAM_SUCCESS)
        rc = pam_acct_mgmt(a->pam, 0);
    if (rc == PAM_SUCCESS) {
        const void *name = NULL;
        rc = pam_get_item(a->pam, PAM_USER, &name);
        if (rc == PAM_SUCCESS && (!name || strcmp(name, a->name)))
            rc = PAM_USER_UNKNOWN;
    }
    *status = rc;
    if (rc == PAM_SUCCESS)
        return a;
    if (answer) {
        *answer = (struct reply){ .status = ERROR };
        const char *msg = a->error[0] ? a->error : pam_strerror(a->pam, rc);
        snprintf(answer->message, sizeof(answer->message), "%s", msg);
    }
    if (a->pam)
        pam_end(a->pam, rc);
    free(a);
    return NULL;
}

int account(const struct user *u, struct auth **handle)
{
    int rc;
    *handle = authenticate(u, NULL, NULL, &rc);
    switch (rc) {
    case PAM_SUCCESS:
        return 1;
    case PAM_OPEN_ERR:
    case PAM_SYMBOL_ERR:
    case PAM_SERVICE_ERR:
    case PAM_SYSTEM_ERR:
    case PAM_BUF_ERR:
    case PAM_CONV_ERR:
    case PAM_AUTHINFO_UNAVAIL:
    case PAM_ABORT:
        return -1;
    default:
        return 0;
    }
}

int open_session(struct auth *a)
{
    int rc = pam_setcred(a->pam, PAM_ESTABLISH_CRED);
    if (rc != PAM_SUCCESS) {
        LOG_LIMITED("PAM credential setup failed (%d)\n", rc);
        return -1;
    }
    a->established = 1;
    rc = pam_open_session(a->pam, 0);
    if (rc != PAM_SUCCESS)
        LOG_LIMITED("PAM open failed (%d)\n", rc);
    a->opened = rc == PAM_SUCCESS;
    return !a->opened;
}

void end_session(struct auth *a)
{
    if (!a)
        return;
    int rc = a->opened ? pam_close_session(a->pam, 0) : PAM_SUCCESS;
    if (rc != PAM_SUCCESS)
        LOG_LIMITED("PAM close failed (%d)\n", rc);
    if (a->established) {
        int status = pam_setcred(a->pam, PAM_DELETE_CRED);
        if (status != PAM_SUCCESS)
            LOG_LIMITED("PAM credential removal failed (%d)\n", status);
        if (rc == PAM_SUCCESS)
            rc = status;
    }
    pam_end(a->pam, rc);
    free(a);
}

int greet(int fd, const struct users *users, struct selection *chosen)
{
    int refresh = 0;
    struct request req = {0};
    struct reply answer = { .status = ERROR, .message = "Login unavailable" };
    if (receive_request(fd, &req))
        goto out;
    if (req.op == LIST) {
        answer = (struct reply){ .status = OK, .count = users->count };
        if (!send_all(fd, &answer, sizeof(answer)))
            for (size_t i = 0; i < users->count; ++i)
                if (send_all(fd, &users->list[i].id, sizeof(struct identity)))
                    break;
        goto out;
    }
    refresh = 1;
    for (size_t i = 0; i < users->count; ++i) {
        const struct user *u = &users->list[i];
        if (strcmp(req.user, u->id.name))
            continue;
        if (!current_user(u))
            break;
        if (req.op == PICK || !req.password[0]) {
            answer = (struct reply){ .status = PROMPT };
            refresh = 0;
            break;
        }
        int status;
        struct auth *a = authenticate(u, req.password, &answer, &status);
        wipe(req.password, sizeof(req.password));
        refresh = status == PAM_USER_UNKNOWN;
        if (a) {
            answer = (struct reply){ .status = OK };
            if (send_all(fd, &answer, sizeof(answer)))
                end_session(a);
            else
                *chosen = (struct selection){ u, a };
            goto out;
        }
        break;
    }
    send_all(fd, &answer, sizeof(answer));
out:
    wipe(&req, sizeof(req));
    return refresh;
}
