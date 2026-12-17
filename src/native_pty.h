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
/* Returns 1 if the slave has ever been opened, 0 if unopened, or a GEMDOS error. */
int32_t native_pty_slave_opened(const NativePty *pty);
int32_t native_pty_error(const NativePty *pty);
bool native_pty_resize(NativePty *pty, uint16_t rows, uint16_t cols);
bool native_pty_set_emucon(NativePty *pty);
void native_pty_aes_key(NativePty *pty, uint16_t key, uint16_t modifiers);
void native_pty_key(NativePty *pty, uint8_t character);
void native_pty_arrow(NativePty *pty, VTermKey key);

#endif
