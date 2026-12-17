/* SPDX-License-Identifier: GPL-3.0-only */

#include <mint/mintbind.h>
#include <stdio.h>
#include <stdlib.h>

#include <gemerror.h>
#include <pty_abi.h>

#if __has_include(<ptos_keycodes.h>)
#include <ptos_keycodes.h>
#endif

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

    if (!terminal_atari_key(pty->terminal, character, VTERM_MOD_NONE)) {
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

/* CUIS_KEYMAP_LOOKUP, the same scalar lookup EmuDesk uses for shortcuts.
 * AES supplies the scan code but may suppress the text for Alt combinations
 * or replace it with a control byte. Tables 0 and 1 map the base and
 * shifted key respectively. */
static long lookup_key(unsigned scan, bool shifted)
{
    enum { KEYMAP_LOOKUP = 71 };

#if defined(__arm__)
    const uint64_t arguments[6] = {scan, shifted};
    register uint32_t selector __asm__("r0") = KEYMAP_LOOKUP;
    register const uint64_t *params __asm__("r1") = arguments;
    __asm__ volatile ("svc 23" : "+r"(selector) : "r"(params) : "memory", "cc");
    return (int32_t)selector;
#elif defined(__m68k__)
    const uint64_t arguments[6] = {scan, shifted};
    register uint32_t selector __asm__("d0") = 0x43554953; /* CUIS */
    register uint32_t function __asm__("d1") = KEYMAP_LOOKUP;
    register const uint64_t *params __asm__("d2") = arguments;
    __asm__ volatile ("trap #2" : "+d"(selector) : "d"(function), "d"(params) : "memory", "cc");
    return (int32_t)selector;
#elif defined(__x86_64__) && defined(__ILP32__)
    register uint64_t selector __asm__("rax") = (UINT64_C(0x103) << 32) | KEYMAP_LOOKUP;
    register uint64_t code __asm__("rdi") = scan;
    register uint64_t table __asm__("rsi") = shifted;
    __asm__ volatile ("syscall" : "+a"(selector) : "r"(code), "r"(table) : "rcx", "r11", "memory", "cc");
    return (int32_t)selector;
#else
    (void)scan;
    (void)shifted;
    return EINVFN;
#endif
}

static VTermKey atari_arrow(unsigned scan)
{
    switch (scan) {
    case 0x48: return VTERM_KEY_UP;
    case 0x4b: return VTERM_KEY_LEFT;
    case 0x4d: return VTERM_KEY_RIGHT;
    case 0x50: return VTERM_KEY_DOWN;
    default: return VTERM_KEY_NONE;
    }
}

static VTermKey atari_function_key(unsigned scan, VTermModifier *modifiers)
{
    static const VTermKey keys[] = {
        [0x01] = VTERM_KEY_ESCAPE, [0x0e] = VTERM_KEY_BACKSPACE, [0x0f] = VTERM_KEY_TAB,
        [0x1c] = VTERM_KEY_ENTER, [0x47] = VTERM_KEY_HOME, [0x49] = VTERM_KEY_PAGEUP,
        [0x4a] = VTERM_KEY_KP_MINUS, [0x4e] = VTERM_KEY_KP_PLUS,
        [0x4f] = VTERM_KEY_END, [0x51] = VTERM_KEY_PAGEDOWN, [0x52] = VTERM_KEY_INS,
        [0x53] = VTERM_KEY_DEL, [0x65] = VTERM_KEY_KP_DIVIDE, [0x66] = VTERM_KEY_KP_MULT,
        [0x67] = VTERM_KEY_KP_7, [0x68] = VTERM_KEY_KP_8, [0x69] = VTERM_KEY_KP_9,
        [0x6a] = VTERM_KEY_KP_4, [0x6b] = VTERM_KEY_KP_5, [0x6c] = VTERM_KEY_KP_6,
        [0x6d] = VTERM_KEY_KP_1, [0x6e] = VTERM_KEY_KP_2, [0x6f] = VTERM_KEY_KP_3,
        [0x70] = VTERM_KEY_KP_0, [0x71] = VTERM_KEY_KP_PERIOD, [0x72] = VTERM_KEY_KP_ENTER,
        [0x73] = VTERM_KEY_LEFT, [0x74] = VTERM_KEY_RIGHT, [0x77] = VTERM_KEY_HOME
    };
    VTermKey arrow = atari_arrow(scan);

    if (arrow != VTERM_KEY_NONE)
        return arrow;
    if (scan >= 0x3b && scan <= 0x44)
        return VTERM_KEY_FUNCTION(scan - 0x3b + 1);
#if defined(__x86_64__) && defined(PTOS_KEY_PC_F11)
    if (scan == PTOS_KEY_PC_F11)
        return VTERM_KEY_FUNCTION(11);
    if (scan == PTOS_KEY_PC_F12)
        return VTERM_KEY_FUNCTION(12);
#elif defined(__x86_64__)
    /* Older pt/OS builds used the colliding scan codes for unshifted F11/F12. */
    if (!(*modifiers & VTERM_MOD_SHIFT) && (scan == 0x57 || scan == 0x58))
        return VTERM_KEY_FUNCTION(scan - 0x57 + 11);
#endif
    /* IKBD uses distinct scan codes for Shift+F1 through Shift+F10 and
     * for Ctrl+Left, Ctrl+Right and Ctrl+Home. */
    if (scan >= 0x54 && scan <= 0x5d) {
        *modifiers |= VTERM_MOD_SHIFT;
        return VTERM_KEY_FUNCTION(scan - 0x54 + 1);
    }
    if (scan == 0x73 || scan == 0x74 || scan == 0x77)
        *modifiers |= VTERM_MOD_CTRL;
    return scan < sizeof(keys) / sizeof(*keys) ? keys[scan] : VTERM_KEY_NONE;
}

void native_pty_aes_key(NativePty *pty, uint16_t key, uint16_t state)
{
    uint8_t byte = (uint8_t)key;
    unsigned scan = key >> 8;

    if (!native_pty_active(pty) || pty->draining)
        return;
    if (!terminal_kitty_keyboard(pty->terminal)) {
        uint8_t upper = byte & ~0x20;
        VTermKey arrow = atari_arrow(scan);

        if ((state & K_CTRL) && upper >= 'A' && upper <= 'Z')
            byte &= 0x1f;
        if (byte)
            native_pty_key(pty, byte);
        else if (arrow != VTERM_KEY_NONE)
            native_pty_arrow(pty, arrow);
        return;
    }

    VTermModifier modifiers = VTERM_MOD_NONE;
    if (state & (K_LSHIFT | K_RSHIFT))
        modifiers |= VTERM_MOD_SHIFT;
    if (state & K_CTRL)
        modifiers |= VTERM_MOD_CTRL;
    if (state & K_ALT)
        modifiers |= VTERM_MOD_ALT;

    /* IKBD offsets the numeric row's scan codes for Alt combinations. */
    if (scan >= 0x78 && scan <= 0x83) {
        scan -= 0x76;
        modifiers |= VTERM_MOD_ALT;
    }
    VTermKey function = atari_function_key(scan, &modifiers);
    VTermModifier control = modifiers & (VTERM_MOD_ALT | VTERM_MOD_CTRL);
    bool has_text = byte >= ' ' && byte != 0x7f;
    bool keypad_text = function >= VTERM_KEY_KP_0 && function <= VTERM_KEY_KP_EQUAL &&
                       has_text && !control;
    bool ok;
    if (function != VTERM_KEY_NONE && !keypad_text) {
        ok = terminal_key(pty->terminal, function, modifiers);
    } else {
        long base = scan && control ? lookup_key(scan, false) : 0;
        /* An alternate key table can turn Alt into a text-producing key,
         * for example Alt+Q into '@'. Keep the text in that case. */
        if (control == VTERM_MOD_ALT && has_text && byte != base &&
            byte != lookup_key(scan, modifiers & VTERM_MOD_SHIFT))
            base = 0;
        if (base >= ' ' && base <= UINT8_MAX && base != 0x7f)
            ok = terminal_atari_key(pty->terminal, (uint8_t)base, modifiers);
        else if (byte)
            ok = terminal_atari_key(pty->terminal, byte, VTERM_MOD_NONE);
        else
            return;
    }

    if (ok)
        update_interests(pty);
    else
        finish(pty, EGENRL);
}
