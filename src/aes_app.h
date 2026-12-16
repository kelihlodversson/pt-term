/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_AES_APP_H
#define PTTERM_AES_APP_H

#include "native_pty.h"
#include "vdi_terminal.h"

typedef struct AesSession {
    struct AesSession *next;
    Terminal *terminal;
    NativePty *pty;
    VdiTerminal view;
    char title[48];
    short window;
    short launch_peer;
    uint32_t launch_token;
    bool window_open;
    bool close_if_cancelled;
    bool layout_failed;
} AesSession;

typedef struct {
    AESGLOBAL aes;
    AesLoop *loop;
    AesSession *sessions;
    AesSession *current;
    OBJECT *menu;
    OBJECT *about;
    GRECT about_bounds;
    short id;
    bool resource_loaded;
    bool menu_installed;
    bool running;
    bool show_about;
    bool button_down;
} AesApp;

/* Returns a startup error string, or NULL on success. */
const char *aes_app_open(AesApp *app);
int32_t aes_app_step(AesApp *app, int64_t milliseconds);
void aes_app_close(AesApp *app);

#endif
