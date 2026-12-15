/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_NATIVE_PTY_H
#define PTTERM_NATIVE_PTY_H

#include "aes_loop.h"
#include "terminal.h"

typedef struct NativePty NativePty;

/* The caller owns the loop and the terminal model. The PTY owns its master
 * descriptor and unregisters it before closing it. */
NativePty *native_pty_open(AesLoop *loop, Terminal *terminal, uint16_t rows, uint16_t cols);
void native_pty_close(NativePty *pty);
const char *native_pty_slave_path(const NativePty *pty);
bool native_pty_active(const NativePty *pty);
bool native_pty_busy(const NativePty *pty);
int32_t native_pty_error(const NativePty *pty);
bool native_pty_resize(NativePty *pty, uint16_t rows, uint16_t cols);
void native_pty_key(NativePty *pty, uint8_t character);

#endif
