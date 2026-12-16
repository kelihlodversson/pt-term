/* SPDX-License-Identifier: GPL-3.0-only */

#include <mint/mintbind.h>
#include <stdio.h>
#include <stdlib.h>

#include <gemerror.h>
#include <pty_abi.h>

#include "native_pty.h"

enum { IO_CHUNK = 1024 };

struct NativePty {
    AesLoop *loop;
    Terminal *terminal;
    gemdos_fd_t master;
    int32_t error;
    bool watched;
    bool draining;
    bool emucon;
    char path[sizeof("V:/dev/pts/4294967295")];
    char input[IO_CHUNK];
    size_t input_offset;
    size_t input_length;
};

static void finish(NativePty *pty, int32_t error)
{
    if (pty->watched) {
        if (!terminal_end_input(pty->terminal) && error == E_OK)
            error = EGENRL;
        aes_loop_unwatch(pty->loop, pty->master);
        pty->watched = false;
    }
    if (pty->master >= 0) {
        Fclose(pty->master);
        pty->master = -1;
    }
    pty->error = error;
}

static void update_interests(NativePty *pty)
{
    const char *bytes;
    uint16_t events = pty->input_length ? 0 : PTOS_POLLIN;

    if (!pty->draining && terminal_output(pty->terminal, &bytes))
        events |= PTOS_POLLOUT;
    aes_loop_set_events(pty->loop, pty->master, events);
}

static long write_output(NativePty *pty)
{
    const char *bytes;
    size_t length = terminal_output(pty->terminal, &bytes);

    if (!length)
        return E_OK;
    long count = Fwrite(pty->master, length < IO_CHUNK ? length : IO_CHUNK, bytes);
    if (count > 0) {
        terminal_output_consume(pty->terminal, (size_t)count);
        return E_OK;
    }
    if (count == EGENRL) {
        /* The slave can close after AES reported write readiness. */
        pty->draining = true;
        return E_OK;
    }
    return count == EAGAIN || count == EINTR ? E_OK : count;
}

static bool feed_input(NativePty *pty)
{
    do {
        if (pty->draining) {
            const char *bytes;
            size_t length;
            while ((length = terminal_output(pty->terminal, &bytes)))
                terminal_output_consume(pty->terminal, length);
        }

        size_t consumed;
        if (!terminal_feed_ready(pty->terminal, pty->input + pty->input_offset,
                                 pty->input_length, &consumed))
            return false;
        pty->input_offset += consumed;
        pty->input_length -= consumed;
    } while (pty->input_length && pty->draining);
    return true;
}

static void pty_ready(int32_t fd, uint16_t revents, void *data)
{
    NativePty *pty = data;

    if (revents & PTOS_POLLNVAL) {
        finish(pty, EIHNDL);
        return;
    }
    if (revents & PTOS_POLLHUP)
        pty->draining = true;
    if ((revents & PTOS_POLLERR) && !pty->draining) {
        finish(pty, EGENRL);
        return;
    }
    if ((revents & PTOS_POLLOUT) && !pty->draining) {
        long error = write_output(pty);
        if (error < 0) {
            finish(pty, error);
            return;
        }
    }

    if (pty->input_length && !feed_input(pty)) {
        finish(pty, EGENRL);
        return;
    }
    if (!pty->input_length && ((revents & PTOS_POLLIN) || pty->draining)) {
        long count = Fread(fd, sizeof(pty->input), pty->input);
        if (count > 0) {
            pty->input_offset = 0;
            pty->input_length = (size_t)count;
            if (!feed_input(pty)) {
                finish(pty, EGENRL);
                return;
            }
        } else if (count == 0 || count == EGENRL || (count == EAGAIN && pty->draining)) {
            /* pTOS returns EGENRL after the last slave closes and its output drains. */
            finish(pty, E_OK);
            return;
        } else if (count != EINTR && count != EAGAIN) {
            finish(pty, count);
            return;
        }
    }
    update_interests(pty);
}

NativePty *native_pty_open(AesLoop *loop, Terminal *terminal, uint16_t rows, uint16_t cols)
{
    int32_t number, unlocked = 0;
    NativePty *pty = calloc(1, sizeof(*pty));

    if (!pty)
        return NULL;
    pty->loop = loop;
    pty->terminal = terminal;
    pty->master = Fopen("V:/dev/ptmx", O_RDWR | O_NONBLOCK);
    if (pty->master < 0 ||
        Fcntl(pty->master, FD_CLOEXEC, F_SETFD) < 0 ||
        Fcntl(pty->master, (long)(uintptr_t)&number, PTOS_TIOCGPTN) < 0 ||
        !native_pty_resize(pty, rows, cols) ||
        Fcntl(pty->master, (long)(uintptr_t)&unlocked, PTOS_TIOCSPTLCK) < 0 ||
        !aes_loop_watch(loop, pty->master, PTOS_POLLIN, pty_ready, pty)) {
        native_pty_close(pty);
        return NULL;
    }
    terminal_begin_input(terminal, false);
    pty->watched = true;
    snprintf(pty->path, sizeof(pty->path), "V:/dev/pts/%lu", (unsigned long)(uint32_t)number);
    return pty;
}

void native_pty_close(NativePty *pty)
{
    finish(pty, E_OK);
    free(pty);
}

const char *native_pty_slave_path(const NativePty *pty)
{
    return pty->path;
}

bool native_pty_active(const NativePty *pty)
{
    return pty && pty->master >= 0;
}

int32_t native_pty_slave_opened(const NativePty *pty)
{
    struct ptos_pty_info info;

    if (!native_pty_active(pty))
        return 0;
    long result = Fcntl(pty->master, (long)(uintptr_t)&info, PTOS_TIOCGPTINFO);
    return result < 0 ? result : (info.flags & PTOS_PTY_SLAVE_OPENED) != 0;
}

int32_t native_pty_error(const NativePty *pty)
{
    return pty->error;
}

bool native_pty_resize(NativePty *pty, uint16_t rows, uint16_t cols)
{
    struct ptos_winsize winsize = {.rows = rows, .cols = cols};

    return !native_pty_active(pty) ||
           Fcntl(pty->master, (long)(uintptr_t)&winsize, PTOS_TIOCSWINSZ) == 0;
}

bool native_pty_set_emucon(NativePty *pty)
{
    struct ptos_termios settings;

    if (!native_pty_active(pty) ||
        Fcntl(pty->master, (long)(uintptr_t)&settings, PTOS_TCGETS) != 0)
        return false;
    /* GEM supplies BS for Backspace and DEL for Delete. Keep them distinct
     * in EmuCON, and let cooked child commands erase with the same key. */
    settings.cc[PTOS_PTY_VERASE] = '\b';
    if (Fcntl(pty->master, (long)(uintptr_t)&settings, PTOS_TCSETS) != 0)
        return false;
    pty->emucon = true;
    terminal_begin_input(pty->terminal, true);
    return true;
}

static bool suppress_legacy_emucon_arrows(const NativePty *pty)
{
    struct ptos_termios settings;

    /* Auto preserves compatibility with the BIOS editor. Explicit
     * terminal modes send cursor keys to the PTY in their own protocol. */
    return pty->emucon && terminal_mode(pty->terminal) == TERMINAL_MODE_AUTO &&
           Fcntl(pty->master, (long)(uintptr_t)&settings, PTOS_TCGETS) == 0 &&
           settings.lflag == 0;
}

void native_pty_key(NativePty *pty, uint8_t character)
{
    if (!native_pty_active(pty) || pty->draining)
        return;

    if (!terminal_atari_key(pty->terminal, character)) {
        finish(pty, EGENRL);
        return;
    }
    update_interests(pty);
}

void native_pty_arrow(NativePty *pty, VTermKey key)
{
    if (!native_pty_active(pty) || pty->draining || suppress_legacy_emucon_arrows(pty))
        return;

    if (!terminal_key(pty->terminal, key, VTERM_MOD_NONE)) {
        finish(pty, EGENRL);
        return;
    }
    update_interests(pty);
}
