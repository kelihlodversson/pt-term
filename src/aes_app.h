/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_AES_APP_H
#define PTTERM_AES_APP_H

#include "native_pty.h"
#include "vdi_terminal.h"

typedef struct {
    AESGLOBAL aes;
    AesLoop *loop;
    Terminal *terminal;
    NativePty *pty;
    VdiTerminal view;
    char title[48];
    OBJECT *menu;
    OBJECT *about;
    GRECT about_bounds;
    short id;
    short window;
    short launch_peer;
    bool resource_loaded;
    bool menu_installed;
    bool window_open;
    bool running;
    bool show_about;
    bool button_down;
    bool layout_failed;
} AesApp;

/* Returns a startup error string, or NULL on success. */
const char *aes_app_open(AesApp *app);
int32_t aes_app_step(AesApp *app, int64_t milliseconds);
void aes_app_close(AesApp *app);

#endif
