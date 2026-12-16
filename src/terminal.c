/* SPDX-License-Identifier: GPL-3.0-only */

#include "terminal.h"
#include "atari_st.h"

#include <setjmp.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    MAX_ENGINE_BYTES = 8 * 1024 * 1024,
    FEED_CHUNK = 4096,
    OUTPUT_CAPACITY = 4096,
    REPLY_RESERVE = 512,
    TITLE_CAPACITY = 256,
    KITTY_DISAMBIGUATE = 1,
    KEYBOARD_STACK_CAPACITY = 16
};

/* libvterm assumes its allocator succeeds, even midway through resize.
 * Track every block so a failed allocation can discard the partial engine. */
typedef union Allocation Allocation;
union Allocation {
    max_align_t alignment;
    struct {
        Allocation *next;
        size_t size;
    } block;
};

typedef struct {
    uint8_t flags[KEYBOARD_STACK_CAPACITY];
    unsigned length;
} KeyboardStack;

struct Terminal {
    VTerm *vterm;
    VTermState *state;
    VTermScreen *screen;
    VTermScreenCallbacks callbacks;
    VTermScreenCallbacks screen_callbacks;
    void *user;
    Allocation *allocations;
    size_t allocated;
    jmp_buf allocation_error;
    char output[OUTPUT_CAPACITY];
    size_t output_start;
    size_t output_length;
    bool output_overflow;
    TerminalMode mode;
    TerminalEncoding encoding, detected_encoding;
    bool atari_console, detected_vt52;
    bool alternate_screen;
    KeyboardStack keyboard[2];
    enum { INPUT_TEXT, INPUT_ESCAPE, INPUT_STRING, INPUT_STRING_ESCAPE,
           VT52_PARAMETER, VT52_ROW, VT52_COLUMN } input_state;
    unsigned vt52_command, vt52_row;
    VTermPos vt52_saved_cursor;
    unsigned char utf8[4];
    unsigned utf8_length, utf8_expected;
    char title[TITLE_CAPACITY];
    char pending_title[TITLE_CAPACITY];
    size_t title_length;
    bool title_discarded;
};

static bool use_vt52(const Terminal *terminal);

static bool valid_size(int rows, int cols)
{
    return rows >= 1 && rows <= TERMINAL_MAX_ROWS && cols >= 2 && cols <= TERMINAL_MAX_COLS &&
           rows * cols <= TERMINAL_MAX_CELLS;
}

static void *allocate_block(size_t size, void *user)
{
    Terminal *terminal = user;
    Allocation *allocation;

    if (size > MAX_ENGINE_BYTES ||
        size + sizeof(*allocation) > MAX_ENGINE_BYTES - terminal->allocated)
        longjmp(terminal->allocation_error, 1);
    allocation = calloc(1, sizeof(*allocation) + size);
    if (!allocation)
        longjmp(terminal->allocation_error, 1);

    allocation->block.size = sizeof(*allocation) + size;
    allocation->block.next = terminal->allocations;
    terminal->allocations = allocation;
    terminal->allocated += allocation->block.size;
    return allocation + 1;
}

static void free_block(void *ptr, void *user)
{
    Terminal *terminal = user;
    Allocation **link = &terminal->allocations;
    Allocation *allocation;

    if (!ptr)
        return;

    allocation = (Allocation *)ptr - 1;
    while (*link != allocation)
        link = &(*link)->block.next;
    *link = allocation->block.next;
    terminal->allocated -= allocation->block.size;
    free(allocation);
}

static const VTermAllocatorFunctions allocator = {
    .malloc = allocate_block,
    .free = free_block
};

static void discard_engine(Terminal *terminal)
{
    while (terminal->allocations)
        free_block(terminal->allocations + 1, terminal);
    terminal->vterm = NULL;
    terminal->state = NULL;
    terminal->screen = NULL;
}

static void enqueue_output(const char *bytes, size_t length, void *user)
{
    Terminal *terminal = user;
    size_t end = (terminal->output_start + terminal->output_length) % OUTPUT_CAPACITY;
    size_t first = OUTPUT_CAPACITY - end;

    if (terminal->output_overflow || length > OUTPUT_CAPACITY - terminal->output_length) {
        terminal->output_overflow = true;
        return;
    }
    if (first > length)
        first = length;

    memcpy(terminal->output + end, bytes, first);
    memcpy(terminal->output, bytes + first, length - first);
    terminal->output_length += length;
}

static unsigned keyboard_flags(const KeyboardStack *stack)
{
    return stack->length ? stack->flags[stack->length - 1] : 0;
}

static int keyboard_csi(const char *leader, const long args[], int count,
                        const char *intermed, char command, void *user)
{
    Terminal *terminal = user;

    if (command != 'u' || !leader || !leader[0] || leader[1] || intermed ||
        use_vt52(terminal) || count > 2 || count < 1 ||
        CSI_ARG_HAS_MORE(args[0]) || (count == 2 && CSI_ARG_HAS_MORE(args[1])))
        return 0;

    KeyboardStack *stack = &terminal->keyboard[terminal->alternate_screen];
    unsigned value = CSI_ARG_OR(args[0], 0);
    unsigned flags = value & KITTY_DISAMBIGUATE;

    switch (leader[0]) {
    case '?':
        if (count != 1 || !CSI_ARG_IS_MISSING(args[0]))
            return 0;
        enqueue_output(keyboard_flags(stack) ? "\x1b[?1u" : "\x1b[?0u", 5, terminal);
        break;
    case '=': {
        unsigned mode = count == 2 ? CSI_ARG_OR(args[1], 1) : 1;
        unsigned current = keyboard_flags(stack);

        if (mode == 2)
            flags |= current;
        else if (mode == 3)
            flags = current & ~flags;
        else if (mode != 1)
            return 0;
        if (!stack->length)
            stack->length = 1;
        stack->flags[stack->length - 1] = flags;
        break;
    }
    case '>':
        if (count != 1)
            return 0;
        if (stack->length == KEYBOARD_STACK_CAPACITY) {
            memmove(stack->flags, stack->flags + 1, sizeof(stack->flags) - 1);
            --stack->length;
        }
        stack->flags[stack->length++] = flags;
        break;
    case '<':
        if (count != 1)
            return 0;
        value = CSI_ARG_OR(args[0], 1);
        stack->length -= value < stack->length ? value : stack->length;
        break;
    default:
        return 0;
    }
    return 1;
}

static const VTermStateFallbacks state_fallbacks = { .csi = keyboard_csi };

static int damage(VTermRect rect, void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.damage && terminal->callbacks.damage(rect, terminal->user);
}

static int move_rect(VTermRect dest, VTermRect src, void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.moverect &&
           terminal->callbacks.moverect(dest, src, terminal->user);
}

static int move_cursor(VTermPos pos, VTermPos old, int visible, void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.movecursor &&
           terminal->callbacks.movecursor(pos, old, visible, terminal->user);
}

static bool finish_title(Terminal *terminal, VTermStringFragment fragment)
{
    if (fragment.initial) {
        terminal->title_length = 0;
        terminal->title_discarded = false;
    }

    if (fragment.len >= TITLE_CAPACITY - terminal->title_length)
        terminal->title_discarded = true;
    if (!terminal->title_discarded && fragment.len) {
        memcpy(terminal->pending_title + terminal->title_length, fragment.str, fragment.len);
        terminal->title_length += fragment.len;
    }

    if (!fragment.final || terminal->title_discarded)
        return false;

    memcpy(terminal->title, terminal->pending_title, terminal->title_length);
    terminal->title[terminal->title_length] = '\0';
    return true;
}

static int set_property(VTermProp prop, VTermValue *value, void *user)
{
    Terminal *terminal = user;
    VTermValue title;

    if (prop == VTERM_PROP_TITLE) {
        if (!finish_title(terminal, value->string))
            return 1;

        title.string = (VTermStringFragment){
            .str = terminal->title, .len = terminal->title_length,
            .initial = true, .final = true
        };
        value = &title;
    }

    if (prop == VTERM_PROP_ALTSCREEN)
        terminal->alternate_screen = value->boolean;

    if (terminal->callbacks.settermprop)
        terminal->callbacks.settermprop(prop, value, terminal->user);
    return 1;
}

static int bell(void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.bell && terminal->callbacks.bell(terminal->user);
}

static int resize(int rows, int cols, void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.resize && terminal->callbacks.resize(rows, cols, terminal->user);
}

static int push_line(int cols, const VTermScreenCell *cells, void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.sb_pushline &&
           terminal->callbacks.sb_pushline(cols, cells, terminal->user);
}

static int pop_line(int cols, VTermScreenCell *cells, void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.sb_popline &&
           terminal->callbacks.sb_popline(cols, cells, terminal->user);
}

static int clear_history(void *user)
{
    Terminal *terminal = user;
    return terminal->callbacks.sb_clear && terminal->callbacks.sb_clear(terminal->user);
}

Terminal *terminal_create(int rows, int cols, const VTermScreenCallbacks *callbacks, void *user)
{
    Terminal *terminal;
    VTermColor foreground, background;

    if (!valid_size(rows, cols))
        return NULL;

    terminal = calloc(1, sizeof(*terminal));
    if (!terminal)
        return NULL;

    if (setjmp(terminal->allocation_error)) {
        discard_engine(terminal);
        free(terminal);
        return NULL;
    }

    terminal->vterm = vterm_build(&(const struct VTermBuilder){
        .rows = rows, .cols = cols, .allocator = &allocator, .allocdata = terminal,
        .tmpbuffer_len = REPLY_RESERVE
    });
    vterm_set_utf8(terminal->vterm, true);
    vterm_output_set_callback(terminal->vterm, enqueue_output, terminal);

    terminal->state = vterm_obtain_state(terminal->vterm);
    terminal->screen = vterm_obtain_screen(terminal->vterm);
    vterm_color_rgb(&foreground, 208, 208, 208);
    vterm_color_rgb(&background, 0, 0, 0);
    vterm_state_set_default_colors(terminal->state, &foreground, &background);
    vterm_screen_enable_altscreen(terminal->screen, true);
    vterm_screen_reset(terminal->screen, true);
    vterm_screen_set_damage_merge(terminal->screen, VTERM_DAMAGE_SCROLL);

    /* A missing history hook should also avoid libvterm's line copy. */
    if (callbacks)
        terminal->callbacks = *callbacks;
    terminal->user = user;
    terminal->screen_callbacks = (VTermScreenCallbacks){
        .damage = damage, .moverect = move_rect, .movecursor = move_cursor,
        .settermprop = set_property, .bell = bell, .resize = resize,
        .sb_pushline = terminal->callbacks.sb_pushline ? push_line : NULL,
        .sb_popline = terminal->callbacks.sb_popline ? pop_line : NULL,
        .sb_clear = terminal->callbacks.sb_clear ? clear_history : NULL,
    };
    vterm_screen_set_callbacks(terminal->screen, &terminal->screen_callbacks, terminal);
    vterm_state_set_unrecognised_fallbacks(terminal->state, &state_fallbacks, terminal);
    return terminal;
}

void terminal_destroy(Terminal *terminal)
{
    if (!terminal)
        return;
    if (terminal->vterm)
        vterm_free(terminal->vterm);
    discard_engine(terminal);
    free(terminal);
}

bool terminal_resize(Terminal *terminal, int rows, int cols)
{
    if (!terminal->vterm || terminal->output_overflow || !valid_size(rows, cols))
        return false;
    if (setjmp(terminal->allocation_error)) {
        discard_engine(terminal);
        return false;
    }

    vterm_set_size(terminal->vterm, rows, cols);
    vterm_screen_flush_damage(terminal->screen);
    return true;
}

TerminalMode terminal_mode(const Terminal *terminal)
{
    return terminal->mode;
}

void terminal_set_mode(Terminal *terminal, TerminalMode mode)
{
    if (terminal->mode == mode)
        return;
    terminal->mode = mode;
    terminal->detected_vt52 = false;
    if (terminal->input_state == VT52_PARAMETER || terminal->input_state == VT52_ROW ||
        terminal->input_state == VT52_COLUMN)
        terminal->input_state = INPUT_TEXT;
}

TerminalEncoding terminal_encoding(const Terminal *terminal)
{
    return terminal->encoding;
}

static TerminalEncoding effective_encoding(const Terminal *terminal)
{
    return terminal->encoding == TERMINAL_ENCODING_AUTO ? terminal->detected_encoding :
                                                          terminal->encoding;
}

static bool use_vt52(const Terminal *terminal)
{
    return terminal->mode == TERMINAL_MODE_ATARI_VT52 ||
           (terminal->mode == TERMINAL_MODE_AUTO &&
            (terminal->atari_console || terminal->detected_vt52));
}

static uint32_t atari_codepoint(unsigned char byte)
{
    return byte < 0x80 ? byte : atari_st_high[byte - 0x80];
}

static void write_atari(Terminal *terminal, unsigned char byte)
{
    uint32_t scalar = atari_codepoint(byte);
    char text[3];
    size_t size;

    if (scalar < 0x80) {
        text[0] = (char)scalar;
        size = 1;
    } else if (scalar < 0x800) {
        text[0] = (char)(0xc0 | (scalar >> 6));
        text[1] = (char)(0x80 | (scalar & 0x3f));
        size = 2;
    } else {
        text[0] = (char)(0xe0 | (scalar >> 12));
        text[1] = (char)(0x80 | ((scalar >> 6) & 0x3f));
        text[2] = (char)(0x80 | (scalar & 0x3f));
        size = 3;
    }
    vterm_input_write(terminal->vterm, text, size);
}

static void reject_utf8(Terminal *terminal)
{
    if (effective_encoding(terminal) == TERMINAL_ENCODING_UTF8) {
        vterm_input_write(terminal->vterm, "\xef\xbf\xbd", 3);
    } else {
        terminal->detected_encoding = TERMINAL_ENCODING_ATARI_ST;
        for (unsigned i = 0; i < terminal->utf8_length; ++i)
            write_atari(terminal, terminal->utf8[i]);
    }
    terminal->utf8_length = 0;
}

static bool utf8_continuation(const Terminal *terminal, unsigned char byte)
{
    if (byte < 0x80 || byte > 0xbf)
        return false;
    if (terminal->utf8_length > 1)
        return true;
    unsigned char lead = terminal->utf8[0];
    return (lead != 0xe0 || byte >= 0xa0) && (lead != 0xed || byte <= 0x9f) &&
           (lead != 0xf0 || byte >= 0x90) && (lead != 0xf4 || byte <= 0x8f);
}

static void feed_text(Terminal *terminal, unsigned char byte)
{
    if (terminal->utf8_length) {
        if (utf8_continuation(terminal, byte)) {
            terminal->utf8[terminal->utf8_length++] = byte;
            if (terminal->utf8_length == terminal->utf8_expected) {
                terminal->detected_encoding = TERMINAL_ENCODING_UTF8;
                vterm_input_write(terminal->vterm, (const char *)terminal->utf8,
                                  terminal->utf8_length);
                terminal->utf8_length = 0;
            }
            return;
        }
        reject_utf8(terminal);
    }

    if (byte < 0x80 || effective_encoding(terminal) == TERMINAL_ENCODING_ATARI_ST) {
        write_atari(terminal, byte);
        return;
    }

    terminal->utf8[0] = byte;
    terminal->utf8_length = 1;
    if (byte < 0xc2 || byte > 0xf4)
        reject_utf8(terminal);
    else
        terminal->utf8_expected = byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
}

bool terminal_set_encoding(Terminal *terminal, TerminalEncoding encoding)
{
    if (!terminal->vterm || terminal->output_overflow)
        return false;
    if (terminal->encoding == encoding)
        return true;
    if (setjmp(terminal->allocation_error)) {
        discard_engine(terminal);
        return false;
    }

    terminal->encoding = encoding;
    terminal->detected_encoding = TERMINAL_ENCODING_AUTO;
    if (terminal->utf8_length && encoding == TERMINAL_ENCODING_ATARI_ST)
        reject_utf8(terminal);
    vterm_screen_flush_damage(terminal->screen);
    return !terminal->output_overflow;
}

void terminal_begin_input(Terminal *terminal, bool atari_console)
{
    terminal->atari_console = atari_console;
    terminal->detected_vt52 = false;
    terminal->detected_encoding = TERMINAL_ENCODING_AUTO;
    terminal->input_state = INPUT_TEXT;
    terminal->utf8_length = 0;
    terminal_output_consume(terminal, terminal->output_length);
    terminal->vt52_saved_cursor = (VTermPos){0, 0};
    memset(terminal->keyboard, 0, sizeof(terminal->keyboard));
}

bool terminal_end_input(Terminal *terminal)
{
    if (!terminal->vterm || terminal->output_overflow)
        return false;
    if (setjmp(terminal->allocation_error)) {
        discard_engine(terminal);
        return false;
    }
    if (terminal->utf8_length)
        reject_utf8(terminal);
    vterm_input_write(terminal->vterm, "\x18", 1); /* CAN ends a partial ANSI sequence. */
    terminal->input_state = INPUT_TEXT;
    vterm_screen_flush_damage(terminal->screen);
    return !terminal->output_overflow;
}

static void vt52_position(Terminal *terminal, unsigned row, unsigned col)
{
    char position[sizeof("\x1b[65535;65535H")];
    int length = snprintf(position, sizeof(position), "\x1b[%u;%uH", row, col);
    vterm_input_write(terminal->vterm, position, length);
}

static void vt52_parameter(Terminal *terminal, unsigned char byte)
{
    /* The default Atari TT console palette in pixel-value order. */
    static const unsigned short palette[] = {
        0xfff, 0xf00, 0x0f0, 0xff0, 0x00f, 0xf0f, 0x0ff, 0xaaa,
        0x666, 0xf99, 0x9f9, 0xff9, 0x99f, 0xf9f, 0x9ff, 0x000
    };
    unsigned command = terminal->vt52_command;
    char sgr[sizeof("\x1b[48;2;255;255;255m")];
    int length;

    if (command == 'b' || command == 'c') {
        unsigned rgb = palette[byte & 15];
        length = snprintf(sgr, sizeof(sgr), "\x1b[%u;2;%u;%u;%um", command == 'b' ? 38u : 48u,
                          17 * (rgb >> 8), 17 * ((rgb >> 4) & 15), 17 * (rgb & 15));
        vterm_input_write(terminal->vterm, sgr, length);
    } else if (command == '3' || command == '4') {
        /* TosWin2 uses ASCII 0-7 for color and 9 for the default. */
        if ((byte >= '0' && byte <= '7') || byte == '9') {
            const char color[] = {'\x1b', '[', command, byte, 'm'};
            vterm_input_write(terminal->vterm, color, sizeof(color));
        }
    } else {
        /* TosWin2's effect mask uses the VDI text-effect bit positions. */
        static const struct { unsigned mask; const char *on, *off; } effects[] = {
            {1, "\x1b[1m", "\x1b[22m"}, {4, "\x1b[3m", "\x1b[23m"}, {8, "\x1b[4m", "\x1b[24m"}
        };
        for (size_t i = 0; i < sizeof(effects) / sizeof(*effects); ++i) {
            if (!(byte & effects[i].mask))
                continue;
            const char *sequence = command == 'y' ? effects[i].on : effects[i].off;
            vterm_input_write(terminal->vterm, sequence, strlen(sequence));
        }
    }
}

static bool vt52_escape(Terminal *terminal, unsigned char byte)
{
    static const char *const escape[] = {
        ['A'] = "\x1b[A", ['B'] = "\x1b[B", ['C'] = "\x1b[C", ['D'] = "\x1b[D",
        ['E'] = "\x1b[2J\x1b[H", ['F'] = "\x1b(0", ['G'] = "\x1b(B", ['H'] = "\x1b[H",
        ['I'] = "\x1bM", ['J'] = "\x1b[J", ['K'] = "\x1b[K", ['L'] = "\x1b[L\r",
        ['M'] = "\x1b[M\r", ['a'] = "\x1b[P", ['d'] = "\x1b[1J", ['e'] = "\x1b[?25h",
        ['f'] = "\x1b[?25l", ['h'] = "\x1b[4h", ['i'] = "\x1b[4l", ['l'] = "\x1b[2K\r",
        ['o'] = "\x1b[1K", ['p'] = "\x1b[7m", ['q'] = "\x1b[27m", ['u'] = "\x1b[39;49m",
        ['v'] = "\x1b[?7h", ['w'] = "\x1b[?7l"
    };

    if (byte == 'Y') {
        terminal->input_state = VT52_ROW;
    } else if (byte == 'Z') {
        enqueue_output("\x1b/Z", 3, terminal);
    } else if (byte == 'j') {
        terminal->vt52_saved_cursor = terminal_cursor(terminal);
    } else if (byte == 'k') {
        vt52_position(terminal, terminal->vt52_saved_cursor.row + 1,
                      terminal->vt52_saved_cursor.col + 1);
    } else if (strchr("34bcyz", byte)) {
        terminal->input_state = VT52_PARAMETER;
        terminal->vt52_command = byte;
    } else if (byte < sizeof(escape) / sizeof(*escape) && escape[byte]) {
        vterm_input_write(terminal->vterm, escape[byte], strlen(escape[byte]));
    } else {
        return false;
    }
    return true;
}

static void feed_escape(Terminal *terminal, unsigned char byte)
{
    if (byte == '\x1b')
        return;
    if (byte < 0x20 || byte == 0x7f) {
        if (byte == 0x18 || byte == 0x1a)
            terminal->input_state = INPUT_TEXT;
        feed_text(terminal, byte);
        return;
    }
    terminal->input_state = INPUT_TEXT;
    /* ESC D/E/H/M and ESC c already have ANSI meanings. */
    if (terminal->mode == TERMINAL_MODE_AUTO && strchr("34Yabdefhijklopquvwyz", byte))
        terminal->detected_vt52 = true;
    if (use_vt52(terminal) && vt52_escape(terminal, byte))
        return;

    if (byte == 'c') {
        memset(terminal->keyboard, 0, sizeof(terminal->keyboard));
        if (terminal->alternate_screen)
            vterm_state_set_termprop(terminal->state, VTERM_PROP_ALTSCREEN,
                                     &(VTermValue){ .boolean = false });
    }
    const char prefix[] = {'\x1b', byte};
    vterm_input_write(terminal->vterm, prefix, sizeof(prefix));
    if (strchr("]PX^_", byte))
        terminal->input_state = INPUT_STRING;
}

static void feed_input_byte(Terminal *terminal, unsigned char byte)
{
    switch (terminal->input_state) {
    case INPUT_TEXT:
        if (byte == '\x1b') {
            if (terminal->utf8_length)
                reject_utf8(terminal);
            terminal->input_state = INPUT_ESCAPE;
        } else {
            feed_text(terminal, byte);
        }
        break;
    case INPUT_ESCAPE:
        feed_escape(terminal, byte);
        break;
    case INPUT_STRING:
        if (byte == '\x1b') {
            if (terminal->utf8_length)
                reject_utf8(terminal);
            terminal->input_state = INPUT_STRING_ESCAPE;
        } else {
            feed_text(terminal, byte);
            if (byte == '\a' || byte == 0x18 || byte == 0x1a)
                terminal->input_state = INPUT_TEXT;
        }
        break;
    case INPUT_STRING_ESCAPE:
        if (byte == '\\') {
            vterm_input_write(terminal->vterm, "\x1b\\", 2);
            terminal->input_state = INPUT_TEXT;
        } else {
            vterm_input_write(terminal->vterm, "\x18", 1);
            terminal->input_state = INPUT_ESCAPE;
            feed_escape(terminal, byte);
        }
        break;
    case VT52_PARAMETER:
        vt52_parameter(terminal, byte);
        terminal->input_state = INPUT_TEXT;
        break;
    case VT52_ROW:
        terminal->vt52_row = byte < 32 ? 1 : byte - 31;
        terminal->input_state = VT52_COLUMN;
        break;
    case VT52_COLUMN:
        vt52_position(terminal, terminal->vt52_row, byte < 32 ? 1 : byte - 31);
        terminal->input_state = INPUT_TEXT;
        break;
    }
}

static bool feed_bytes(Terminal *terminal, const char *bytes, size_t length,
                       size_t *consumed, bool preserve_output)
{
    *consumed = 0;
    if (!terminal->vterm || terminal->output_overflow)
        return false;
    if (!length)
        return true;
    if (setjmp(terminal->allocation_error)) {
        discard_engine(terminal);
        return false;
    }

    while (*consumed < length && !terminal->output_overflow) {
        size_t remaining = length - *consumed;
        size_t chunk = remaining < FEED_CHUNK ? remaining : FEED_CHUNK;

        if (preserve_output) {
            /* The enabled libvterm handlers emit at most one formatted
             * reply per consumed byte. The format buffer caps its length. */
            size_t budget = (OUTPUT_CAPACITY - terminal->output_length) / REPLY_RESERVE;

            if (!budget)
                break;
            if (chunk > budget)
                chunk = budget;
        }
        for (size_t i = 0; i < chunk; ++i)
            feed_input_byte(terminal, (unsigned char)bytes[*consumed + i]);
        *consumed += chunk;
    }
    vterm_screen_flush_damage(terminal->screen);
    return !terminal->output_overflow;
}

bool terminal_feed(Terminal *terminal, const char *bytes, size_t length)
{
    size_t consumed;
    return feed_bytes(terminal, bytes, length, &consumed, false);
}

bool terminal_feed_ready(Terminal *terminal, const char *bytes, size_t length, size_t *consumed)
{
    return feed_bytes(terminal, bytes, length, consumed, true);
}

bool terminal_atari_key(Terminal *terminal, uint8_t byte)
{
    if (effective_encoding(terminal) == TERMINAL_ENCODING_ATARI_ST) {
        if (!terminal->vterm || terminal->output_overflow)
            return false;
        char key = (char)byte;
        enqueue_output(&key, 1, terminal);
        return !terminal->output_overflow;
    }
    return terminal_unichar(terminal, atari_codepoint(byte), VTERM_MOD_NONE);
}

bool terminal_kitty_keyboard(const Terminal *terminal)
{
    return !use_vt52(terminal) && keyboard_flags(&terminal->keyboard[terminal->alternate_screen]);
}

static void kitty_key_code(Terminal *terminal, unsigned code, char final, VTermModifier modifiers)
{
    char bytes[sizeof("\x1b[1114111;8u")];
    int length;

    if (modifiers)
        length = snprintf(bytes, sizeof(bytes), "\x1b[%u;%u%c", code, 1u + modifiers, final);
    else if (code == 1 && final != 'u')
        length = snprintf(bytes, sizeof(bytes), "\x1b[%c", final);
    else
        length = snprintf(bytes, sizeof(bytes), "\x1b[%u%c", code, final);
    enqueue_output(bytes, (size_t)length, terminal);
}

static bool kitty_function_key(Terminal *terminal, VTermKey key, VTermModifier modifiers)
{
    static const char cursor[] = {
        [VTERM_KEY_UP] = 'A', [VTERM_KEY_DOWN] = 'B', [VTERM_KEY_RIGHT] = 'C',
        [VTERM_KEY_LEFT] = 'D', [VTERM_KEY_HOME] = 'H', [VTERM_KEY_END] = 'F'
    };
    static const unsigned short keypad[] = {
        57399, 57400, 57401, 57402, 57403, 57404, 57405, 57406, 57407, 57408,
        57411, 57413, 57416, 57412, 57409, 57410, 57414, 57415
    };

    if (key == VTERM_KEY_ESCAPE)
        kitty_key_code(terminal, 27, 'u', modifiers);
    else if (key >= VTERM_KEY_KP_0 && key <= VTERM_KEY_KP_EQUAL)
        kitty_key_code(terminal, keypad[key - VTERM_KEY_KP_0], 'u', modifiers);
    else if (key < sizeof(cursor) && cursor[key])
        kitty_key_code(terminal, 1, cursor[key], modifiers);
    else if (key >= VTERM_KEY_FUNCTION(1) && key <= VTERM_KEY_FUNCTION(4))
        kitty_key_code(terminal, 10 + key - VTERM_KEY_FUNCTION_0, '~', modifiers);
    else if (key == VTERM_KEY_ENTER || key == VTERM_KEY_TAB || key == VTERM_KEY_BACKSPACE) {
        char bytes[4];
        size_t length = 0;

        if (modifiers & VTERM_MOD_ALT)
            bytes[length++] = '\x1b';
        if (key == VTERM_KEY_TAB && (modifiers & VTERM_MOD_SHIFT)) {
            memcpy(bytes + length, "\x1b[Z", 3);
            length += 3;
        } else {
            static const char legacy[] = {
                [VTERM_KEY_ENTER] = '\r', [VTERM_KEY_TAB] = '\t', [VTERM_KEY_BACKSPACE] = '\x7f'
            };
            bytes[length++] = key == VTERM_KEY_BACKSPACE && (modifiers & VTERM_MOD_CTRL) ?
                              '\b' : legacy[key];
        }
        enqueue_output(bytes, length, terminal);
    } else {
        return false;
    }
    return true;
}

bool terminal_key(Terminal *terminal, VTermKey key, VTermModifier modifiers)
{
    if (!terminal->vterm || terminal->output_overflow || key <= VTERM_KEY_NONE || key >= VTERM_KEY_MAX)
        return false;
    if (use_vt52(terminal) && !modifiers && key >= VTERM_KEY_UP && key <= VTERM_KEY_RIGHT) {
        static const char arrows[] = {
            [VTERM_KEY_UP - VTERM_KEY_UP] = 'A', [VTERM_KEY_DOWN - VTERM_KEY_UP] = 'B',
            [VTERM_KEY_RIGHT - VTERM_KEY_UP] = 'C', [VTERM_KEY_LEFT - VTERM_KEY_UP] = 'D'
        };
        const char sequence[] = {'\x1b', arrows[key - VTERM_KEY_UP]};
        enqueue_output(sequence, sizeof(sequence), terminal);
    } else if (!terminal_kitty_keyboard(terminal) ||
               !kitty_function_key(terminal, key, modifiers & VTERM_ALL_MODS_MASK)) {
        vterm_keyboard_key(terminal->vterm, key, modifiers & VTERM_ALL_MODS_MASK);
    }
    return !terminal->output_overflow;
}

bool terminal_unichar(Terminal *terminal, uint32_t codepoint, VTermModifier modifiers)
{
    if (!terminal->vterm || terminal->output_overflow || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff))
        return false;
    modifiers &= VTERM_ALL_MODS_MASK;
    if (terminal_kitty_keyboard(terminal) &&
        (codepoint == 27 || (codepoint >= ' ' && codepoint < 0x7f &&
                             (modifiers & (VTERM_MOD_ALT | VTERM_MOD_CTRL)))))
        kitty_key_code(terminal, codepoint, 'u', modifiers);
    else
        vterm_keyboard_unichar(terminal->vterm, codepoint, modifiers);
    return !terminal->output_overflow;
}

size_t terminal_output(const Terminal *terminal, const char **bytes)
{
    size_t first = OUTPUT_CAPACITY - terminal->output_start;
    *bytes = terminal->output + terminal->output_start;
    return first < terminal->output_length ? first : terminal->output_length;
}

void terminal_output_consume(Terminal *terminal, size_t length)
{
    if (length > terminal->output_length)
        length = terminal->output_length;
    terminal->output_start = (terminal->output_start + length) % OUTPUT_CAPACITY;
    terminal->output_length -= length;
}

bool terminal_cell(const Terminal *terminal, VTermPos position, VTermScreenCell *cell)
{
    return terminal->screen && vterm_screen_get_cell(terminal->screen, position, cell);
}

VTermPos terminal_cursor(const Terminal *terminal)
{
    VTermPos position = {0, 0};
    if (terminal->state)
        vterm_state_get_cursorpos(terminal->state, &position);
    return position;
}

const char *terminal_title(const Terminal *terminal)
{
    return terminal->title;
}

void terminal_color_rgb(const Terminal *terminal, VTermColor *color)
{
    if (terminal->state)
        vterm_state_convert_color_to_rgb(terminal->state, color);
}

bool terminal_set_palette(Terminal *terminal, int index, VTermColor color)
{
    if (!terminal->state || index < 0 || index >= 16 || !VTERM_COLOR_IS_RGB(&color))
        return false;
    vterm_state_set_palette_color(terminal->state, index, &color);
    return true;
}
