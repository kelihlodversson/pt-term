/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef PTTERM_TERMINAL_H
#define PTTERM_TERMINAL_H

#include <vterm.h>

typedef struct Terminal Terminal;

typedef enum { TERMINAL_MODE_AUTO, TERMINAL_MODE_ANSI, TERMINAL_MODE_ATARI_VT52 } TerminalMode;
typedef enum { TERMINAL_ENCODING_AUTO, TERMINAL_ENCODING_UTF8,
               TERMINAL_ENCODING_ATARI_ST } TerminalEncoding;

enum { TERMINAL_MAX_ROWS = 200, TERMINAL_MAX_COLS = 256, TERMINAL_MAX_CELLS = 32768 };

/* Callbacks are copied and run synchronously. They may inspect the model.
 * Feed, key, resize and destroy calls must wait until the callback returns.
 * Title events supply a single complete fragment. History storage is provided
 * by the caller through the libvterm scrollback hooks. */
Terminal *terminal_create(int rows, int cols, const VTermScreenCallbacks *callbacks, void *user);
void terminal_destroy(Terminal *terminal);

/* A failed resize leaves the grid as it was if its size was invalid.
 * An allocation failure or output queue overflow ends the session. */
bool terminal_resize(Terminal *terminal, int rows, int cols);
bool terminal_feed(Terminal *terminal, const char *bytes, size_t length);
TerminalMode terminal_mode(const Terminal *terminal);
void terminal_set_mode(Terminal *terminal, TerminalMode mode);
bool terminal_uses_vt52(const Terminal *terminal);
TerminalEncoding terminal_encoding(const Terminal *terminal);
bool terminal_set_encoding(Terminal *terminal, TerminalEncoding encoding);
/* Start fresh detection while retaining the window's explicit choices. */
void terminal_begin_input(Terminal *terminal, bool atari_console);
bool terminal_end_input(Terminal *terminal);
/* Consume a prefix while there is room for replies. A zero-byte success
 * means the caller must drain the output queue before retrying. */
bool terminal_feed_ready(Terminal *terminal, const char *bytes, size_t length, size_t *consumed);
bool terminal_kitty_keyboard(const Terminal *terminal);
bool terminal_atari_key(Terminal *terminal, uint8_t byte, VTermModifier modifiers);
bool terminal_key(Terminal *terminal, VTermKey key, VTermModifier modifiers);
bool terminal_unichar(Terminal *terminal, uint32_t codepoint, VTermModifier modifiers);

/* Peek at the first contiguous span and consume only bytes written to the PTY.
 * The pointer is borrowed until the next mutation of the model. */
size_t terminal_output(const Terminal *terminal, const char **bytes);
void terminal_output_consume(Terminal *terminal, size_t length);

bool terminal_cell(const Terminal *terminal, VTermPos position, VTermScreenCell *cell);
VTermPos terminal_cursor(const Terminal *terminal);
const char *terminal_title(const Terminal *terminal);
void terminal_color_rgb(const Terminal *terminal, VTermColor *color);
bool terminal_set_palette(Terminal *terminal, int index, VTermColor color);

#endif
