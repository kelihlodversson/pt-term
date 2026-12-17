/* SPDX-License-Identifier: GPL-3.0-only */

#include "terminal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static void feed(Terminal *terminal, const char *text)
{
    CHECK(terminal_feed(terminal, text, strlen(text)));
}

static VTermScreenCell cell(Terminal *terminal, int row, int col)
{
    VTermScreenCell result = {0};
    CHECK(terminal_cell(terminal, (VTermPos){row, col}, &result));
    return result;
}

static void test_text_and_color(void)
{
    Terminal *terminal = terminal_create(4, 20, NULL, NULL);
    VTermScreenCell glyph;
    VTermColor red;
    VTermPos cursor;

    CHECK(terminal);
    feed(terminal, "e");
    feed(terminal, "\xcc");
    feed(terminal, "\x81");
    feed(terminal, "\xe6\xbc");
    feed(terminal, "\xa2");
    glyph = cell(terminal, 0, 0);
    CHECK(glyph.chars[0] == 'e' && glyph.chars[1] == 0x301 && glyph.width == 1);
    CHECK(VTERM_COLOR_IS_DEFAULT_FG(&glyph.fg) && glyph.fg.rgb.red == 208);
    CHECK(VTERM_COLOR_IS_DEFAULT_BG(&glyph.bg) && glyph.bg.rgb.red == 0);
    glyph = cell(terminal, 0, 1);
    CHECK(glyph.chars[0] == 0x6f22 && glyph.width == 2);
    CHECK(cell(terminal, 0, 2).chars[0] == UINT32_MAX);
    cursor = terminal_cursor(terminal);
    CHECK(cursor.row == 0 && cursor.col == 3);

    vterm_color_rgb(&red, 173, 2, 4);
    CHECK(terminal_set_palette(terminal, 1, red));
    CHECK(!terminal_set_palette(terminal, 256, red));
    feed(terminal, "\x1b[3");
    feed(terminal, "1;1mR");
    glyph = cell(terminal, 0, 3);
    CHECK(glyph.chars[0] == 'R' && glyph.attrs.bold);
    CHECK(VTERM_COLOR_IS_INDEXED(&glyph.fg) && glyph.fg.indexed.idx == 1);
    terminal_color_rgb(terminal, &glyph.fg);
    CHECK(glyph.fg.rgb.red == 173 && glyph.fg.rgb.green == 2 && glyph.fg.rgb.blue == 4);
    feed(terminal, "\x1b[38;2;12;34;56;48;5;202mT");
    glyph = cell(terminal, 0, 4);
    CHECK(glyph.chars[0] == 'T' && VTERM_COLOR_IS_RGB(&glyph.fg));
    CHECK(glyph.fg.rgb.red == 12 && glyph.fg.rgb.green == 34 && glyph.fg.rgb.blue == 56);
    CHECK(VTERM_COLOR_IS_INDEXED(&glyph.bg) && glyph.bg.indexed.idx == 202);

    feed(terminal, "\x1b[3;4H\x80!");
    CHECK(cell(terminal, 2, 3).chars[0] == 0xfffd);
    CHECK(cell(terminal, 2, 4).chars[0] == '!');

    feed(terminal, "\x1b[4;1Hx\xc3");
    feed(terminal, "\xb8!");
    CHECK(cell(terminal, 3, 0).chars[0] == 'x');
    CHECK(cell(terminal, 3, 1).chars[0] == 0x00f8);
    CHECK(cell(terminal, 3, 2).chars[0] == '!');
    terminal_destroy(terminal);
}

typedef struct {
    int damage;
    int moves;
    int cursors;
    int bells;
    int titles;
    int resizes;
    int pushes;
    int pops;
    int clears;
    int visible;
    int alternate;
    int history_cols;
    VTermScreenCell history[10];
} Events;

static int damage(VTermRect rect, void *data)
{
    Events *events = data;
    CHECK(rect.end_row > rect.start_row && rect.end_col > rect.start_col);
    events->damage++;
    return 1;
}

static int move_rect(VTermRect dest, VTermRect src, void *data)
{
    Events *events = data;
    CHECK(dest.start_row != src.start_row || dest.start_col != src.start_col);
    events->moves++;
    return 1;
}

static int move_cursor(VTermPos pos, VTermPos old, int visible, void *data)
{
    Events *events = data;
    (void)pos;
    (void)old;
    (void)visible;
    events->cursors++;
    return 1;
}

static int property(VTermProp prop, VTermValue *value, void *data)
{
    Events *events = data;
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        events->visible = value->boolean;
        break;
    case VTERM_PROP_ALTSCREEN:
        events->alternate = value->boolean;
        break;
    case VTERM_PROP_TITLE:
        CHECK(value->string.initial && value->string.final);
        CHECK(value->string.len == strlen(value->string.str));
        events->titles++;
        break;
    default:
        break;
    }
    return 1;
}

static int bell(void *data)
{
    Events *events = data;
    events->bells++;
    return 1;
}

static int resize(int rows, int cols, void *data)
{
    Events *events = data;
    CHECK(rows > 0 && cols >= 2);
    events->resizes++;
    return 1;
}

static int push_line(int cols, const VTermScreenCell *cells, void *data)
{
    Events *events = data;
    CHECK(cols > 0 && cols <= 10);
    memcpy(events->history, cells, (size_t)cols * sizeof(*cells));
    events->history_cols = cols;
    events->pushes++;
    return 1;
}

static int pop_line(int cols, VTermScreenCell *cells, void *data)
{
    Events *events = data;
    if (cols != events->history_cols)
        return 0;
    memcpy(cells, events->history, (size_t)cols * sizeof(*cells));
    events->history_cols = 0;
    events->pops++;
    return 1;
}

static int clear_history(void *data)
{
    Events *events = data;
    events->history_cols = 0;
    events->clears++;
    return 1;
}

static void test_callbacks_and_screens(void)
{
    const VTermScreenCallbacks callbacks = {
        .damage = damage, .moverect = move_rect, .movecursor = move_cursor,
        .settermprop = property, .bell = bell, .resize = resize,
        .sb_pushline = push_line, .sb_popline = pop_line, .sb_clear = clear_history
    };
    Events events = {0};
    Terminal *terminal = terminal_create(3, 10, &callbacks, &events);
    char long_title[300];
    int pushes;

    CHECK(terminal);
    feed(terminal, "one\r\ntwo\r\nthree\r\nfour");
    CHECK(events.damage && events.moves && events.cursors);
    CHECK(events.pushes == 1 && events.history[0].chars[0] == 'o');
    CHECK(cell(terminal, 0, 0).chars[0] == 't');
    CHECK(terminal_resize(terminal, 4, 10));
    CHECK(events.resizes == 1 && events.pops == 1);
    CHECK(cell(terminal, 0, 0).chars[0] == 'o');

    pushes = events.pushes;
    feed(terminal, "\x1b[?1049h\x1b[Halt\r\n2\r\n3\r\n4\r\n5");
    CHECK(events.alternate == 1 && events.pushes == pushes);
    feed(terminal, "\x1b[?1049l");
    CHECK(events.alternate == 0 && cell(terminal, 0, 0).chars[0] == 'o');

    CHECK(!terminal_resize(terminal, 200, 256));
    CHECK(!terminal_resize(terminal, 0, 10));
    CHECK(events.resizes == 1 && cell(terminal, 0, 0).chars[0] == 'o');
    CHECK(terminal_resize(terminal, 3, 10));
    CHECK(events.resizes == 2);
    feed(terminal, "\x1b[3J");
    CHECK(events.clears == 1);
    feed(terminal, "\x1b[?25h");
    CHECK(events.visible == 1);
    feed(terminal, "\x1b[?25l\x07");
    CHECK(events.visible == 0 && events.bells == 1);

    feed(terminal, "\x1b]2;pt");
    CHECK(events.titles == 0 && !*terminal_title(terminal));
    feed(terminal, "/Term\x1b");
    feed(terminal, "\\");
    CHECK(events.titles == 1 && strcmp(terminal_title(terminal), "pt/Term") == 0);
    memset(long_title, 'a', sizeof(long_title) - 1);
    long_title[sizeof(long_title) - 1] = '\0';
    feed(terminal, "\x1b]2;");
    feed(terminal, long_title);
    feed(terminal, "\x07");
    CHECK(events.titles == 1 && strcmp(terminal_title(terminal), "pt/Term") == 0);
    feed(terminal, "\x1b]2;new\x07");
    CHECK(events.titles == 2 && strcmp(terminal_title(terminal), "new") == 0);
    terminal_destroy(terminal);
}

static void test_output(void)
{
    Terminal *terminal = terminal_create(3, 20, NULL, NULL);
    Terminal *independent = terminal_create(3, 20, NULL, NULL);
    const char *bytes;
    size_t written, held;

    CHECK(terminal && independent);
    feed(terminal, "\x1b[2;4H\x1b[");
    CHECK(terminal_output(terminal, &bytes) == 0);
    feed(terminal, "6n");
    CHECK(terminal_output(terminal, &bytes) == 6 && memcmp(bytes, "\x1b[2;4R", 6) == 0);
    terminal_output_consume(terminal, 2);
    CHECK(terminal_output(terminal, &bytes) == 4 && memcmp(bytes, "2;4R", 4) == 0);
    terminal_output_consume(terminal, 4);

    CHECK(terminal_key(terminal, VTERM_KEY_UP, VTERM_MOD_NONE));
    CHECK(terminal_unichar(terminal, 0x6f22, VTERM_MOD_NONE));
    CHECK(terminal_output(terminal, &bytes) == 6 && memcmp(bytes, "\x1b[A\xe6\xbc\xa2", 6) == 0);
    terminal_output_consume(terminal, 6);
    CHECK(terminal_output(independent, &bytes) == 0 && terminal_cursor(independent).row == 0);
    CHECK(!terminal_unichar(terminal, 0xd800, VTERM_MOD_NONE));
    CHECK(!terminal_unichar(terminal, 0x110000, VTERM_MOD_NONE));

    for (written = 0; written < 8192; written++)
        if (!terminal_unichar(terminal, 'z', VTERM_MOD_NONE))
            break;
    CHECK(written > 0 && written < 8192);
    CHECK(!terminal_feed(terminal, "X", 1));
    for (held = 0; held < written; ) {
        size_t span = terminal_output(terminal, &bytes);

        CHECK(span > 0 && span <= written - held);
        for (size_t i = 0; i < span; i++)
            CHECK(bytes[i] == 'z');
        terminal_output_consume(terminal, span);
        held += span;
    }
    CHECK(terminal_output(terminal, &bytes) == 0);
    terminal_destroy(independent);
    terminal_destroy(terminal);
}

static void test_vt52(void)
{
    Terminal *terminal = terminal_create(4, 20, NULL, NULL);

    CHECK(terminal);
    terminal_set_mode(terminal, TERMINAL_MODE_ATARI_VT52);
    feed(terminal, "stale\x1b");
    feed(terminal, "EEmuCON");
    CHECK(cell(terminal, 0, 0).chars[0] == 'E');
    feed(terminal, "\x1bY!");
    feed(terminal, "$text\x1b");
    feed(terminal, "D\x1bK");
    CHECK(cell(terminal, 1, 4).chars[0] == 't' && cell(terminal, 1, 7).chars[0] == 0);
    feed(terminal, "\x1b[2;1H?");
    CHECK(cell(terminal, 1, 0).chars[0] == '?');

    /* Atari insert/delete line both move the cursor to column zero. */
    feed(terminal, "\x1bY!&\x1bLx");
    CHECK(cell(terminal, 1, 0).chars[0] == 'x');
    CHECK(cell(terminal, 2, 0).chars[0] == '?');
    feed(terminal, "\x1bY!&\x1bMy");
    CHECK(cell(terminal, 1, 0).chars[0] == 'y');
    terminal_destroy(terminal);
}

static void test_session_modes(void)
{
    Terminal *atari = terminal_create(4, 20, NULL, NULL);
    Terminal *ansi = terminal_create(4, 20, NULL, NULL);
    const char *output;

    CHECK(atari && ansi && terminal_mode(atari) == TERMINAL_MODE_AUTO &&
          terminal_encoding(atari) == TERMINAL_ENCODING_AUTO);
    feed(ansi, "keep\x1b");
    feed(ansi, "E\xc3");
    CHECK(cell(ansi, 0, 0).chars[0] == 'k' && !cell(ansi, 1, 0).chars[0]);
    feed(ansi, "\xbc");
    CHECK(cell(ansi, 1, 0).chars[0] == 0xfc);

    /* Each extension can be the first Atari escape in a new session. */
    feed(atari, "\x1by)x");
    CHECK(cell(atari, 0, 0).chars[0] == 'x' && cell(atari, 0, 0).attrs.bold &&
          cell(atari, 0, 0).attrs.underline);
    terminal_begin_input(atari, false);
    feed(atari, "\x1b[1;1H\x1bz)y");
    CHECK(cell(atari, 0, 0).chars[0] == 'y' && !cell(atari, 0, 0).attrs.bold &&
          !cell(atari, 0, 0).attrs.underline);
    terminal_begin_input(atari, false);
    feed(atari, "\x1b[1;1HAB\r\x1b" "a");
    CHECK(cell(atari, 0, 0).chars[0] == 'B');
    terminal_begin_input(atari, false);
    feed(atari, "\x1b[2J\x1b[H");

    /* Detect split Atari positioning and keep its ANSI extensions active. */
    feed(atari, "\x1bY!");
    feed(atari, "!\x1bj\x1b[3;6H\x1b" "3");
    feed(atari, "1\x1bk\x81");
    VTermScreenCell red = cell(atari, 1, 1);
    CHECK(red.chars[0] == 0xfc && VTERM_COLOR_IS_INDEXED(&red.fg) && red.fg.indexed.idx == 1);
    feed(atari, "\x1b" "b\x82\x1b" "c\x0f\x1by)G\x1bz)H");
    VTermScreenCell styled = cell(atari, 1, 2);
    CHECK(styled.chars[0] == 'G' && styled.attrs.bold && styled.attrs.underline);
    CHECK(VTERM_COLOR_IS_RGB(&styled.fg) && styled.fg.rgb.red == 0 &&
          styled.fg.rgb.green == 255 && styled.fg.rgb.blue == 0);
    CHECK(VTERM_COLOR_IS_RGB(&styled.bg) && styled.bg.rgb.red == 0 &&
          styled.bg.rgb.green == 0 && styled.bg.rgb.blue == 0);
    CHECK(cell(atari, 1, 3).chars[0] == 'H' && !cell(atari, 1, 3).attrs.bold);

    feed(atari, "\x1b]2;Atari");
    feed(atari, "\x1b");
    feed(atari, "\\\x1bZ");
    CHECK(!strcmp(terminal_title(atari), "Atari"));
    CHECK(terminal_key(atari, VTERM_KEY_RIGHT, VTERM_MOD_NONE));
    CHECK(terminal_atari_key(atari, 0x82, VTERM_MOD_NONE));
    CHECK(terminal_output(atari, &output) == 6 && !memcmp(output, "\x1b/Z\x1b" "C\x82", 6));
    CHECK(terminal_atari_key(ansi, 0x82, VTERM_MOD_NONE));
    CHECK(terminal_output(ansi, &output) == 2 && !memcmp(output, "\xc3\xa9", 2));

    terminal_set_mode(atari, TERMINAL_MODE_ANSI);
    CHECK(terminal_set_encoding(atari, TERMINAL_ENCODING_ATARI_ST));
    terminal_begin_input(atari, true);
    CHECK(terminal_mode(atari) == TERMINAL_MODE_ANSI &&
          terminal_encoding(atari) == TERMINAL_ENCODING_ATARI_ST);
    feed(atari, "\x1b[H\x1b" "E\xc3\xbc");
    CHECK(cell(atari, 1, 0).chars[0] == 0x05d1 && cell(atari, 1, 1).chars[0] == 0xb6);
    CHECK(cell(atari, 1, 2).chars[0] == 'G');

    CHECK(terminal_set_encoding(atari, TERMINAL_ENCODING_AUTO));
    feed(atari, "\x1b[4;1H\xe9");
    CHECK(!cell(atari, 3, 0).chars[0]);
    CHECK(terminal_end_input(atari));
    CHECK(cell(atari, 3, 0).chars[0] == 0x03b8);
    terminal_set_mode(atari, TERMINAL_MODE_AUTO);
    terminal_begin_input(atari, false);
    /* A raw palette byte is part of the escape, not evidence about the charset. */
    feed(atari, "\x1b" "b\x82\x1b[4;1H\xc3\xbc");
    VTermScreenCell final = cell(atari, 3, 0);
    CHECK(final.chars[0] == 0xfc && VTERM_COLOR_IS_RGB(&final.fg) && final.fg.rgb.green == 255);

    terminal_destroy(ansi);
    terminal_destroy(atari);
}

static void expect_keyboard_output(Terminal *terminal, const char *expected)
{
    size_t remaining = strlen(expected);
    const char *bytes;

    while (remaining) {
        size_t length = terminal_output(terminal, &bytes);

        if (!length || length > remaining || memcmp(bytes, expected, length)) {
            fprintf(stderr, "Expected %zu bytes:", remaining);
            for (size_t i = 0; i < remaining; ++i)
                fprintf(stderr, " %02x", (unsigned)(unsigned char)expected[i]);
            fprintf(stderr, "\nReceived %zu bytes:", length);
            for (size_t i = 0; i < length; ++i)
                fprintf(stderr, " %02x", (unsigned)(unsigned char)bytes[i]);
            fputc('\n', stderr);
            CHECK(false);
        }
        terminal_output_consume(terminal, length);
        expected += length;
        remaining -= length;
    }
    CHECK(terminal_output(terminal, &bytes) == 0);
}

static void test_kitty_keyboard(void)
{
    Terminal *ansi = terminal_create(4, 20, NULL, NULL);
    Terminal *other = terminal_create(4, 20, NULL, NULL);

    CHECK(ansi && other);
    feed(ansi, "\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u");
    feed(ansi, "\x1b[>");
    feed(ansi, "31u\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?1u");
    CHECK(terminal_key(ansi, VTERM_KEY_ESCAPE, VTERM_MOD_NONE));
    CHECK(terminal_unichar(ansi, 'i', VTERM_MOD_CTRL));
    CHECK(terminal_key(ansi, VTERM_KEY_TAB, VTERM_MOD_NONE));
    CHECK(terminal_unichar(ansi, '[', VTERM_MOD_ALT | VTERM_MOD_SHIFT));
    CHECK(terminal_key(ansi, VTERM_KEY_TAB, VTERM_MOD_CTRL));
    CHECK(terminal_key(ansi, VTERM_KEY_ENTER, VTERM_MOD_SHIFT));
    CHECK(terminal_key(ansi, VTERM_KEY_BACKSPACE, VTERM_MOD_CTRL));
    CHECK(terminal_key(ansi, VTERM_KEY_KP_ENTER, VTERM_MOD_NONE));
    CHECK(terminal_unichar(ansi, 0x00e9, VTERM_MOD_CTRL | VTERM_MOD_SHIFT));
    CHECK(terminal_atari_key(ansi, 0x82, VTERM_MOD_NONE));
    expect_keyboard_output(ansi, "\x1b[27u\x1b[105;5u\t\x1b[91;4u\x1b[9;5u\x1b[13;2u"
                                 "\x1b[127;5u\x1b[57414u\x1b[233;6u\xc3\xa9");
    CHECK(terminal_set_encoding(ansi, TERMINAL_ENCODING_ATARI_ST));
    CHECK(terminal_atari_key(ansi, 0x82, VTERM_MOD_CTRL));
    CHECK(terminal_atari_key(ansi, 0x82, VTERM_MOD_NONE));
    CHECK(terminal_atari_key(ansi, 27, VTERM_MOD_NONE));
    expect_keyboard_output(ansi, "\x1b[233;5u\x82\x1b[27u");

    /* Other sessions and the alternate screen start independently. */
    feed(other, "\x1b[?u");
    CHECK(terminal_key(other, VTERM_KEY_ESCAPE, VTERM_MOD_NONE));
    expect_keyboard_output(other, "\x1b[?0u\x1b");
    feed(ansi, "\x1b[?1049h\x1b[?u\x1b[=1;2u\x1b[?u\x1b[=1;3u\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u\x1b[?1u\x1b[?0u");
    feed(ansi, "\x1b[?1049l\x1b[?u\x1b[>0u\x1b[?u\x1b[<u\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?1u\x1b[?0u\x1b[?1u");
    feed(ansi, "\x1b[<99u\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u");

    /* As in kitty, leaving either screen preserves its stack until a pop or reset. */
    feed(ansi, "\x1b[?1049h\x1b[>1u\x1b[?1049l\x1b[?u"
               "\x1b[?1049h\x1b[?u\x1b[<u\x1b[?u\x1b[?1049l\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u\x1b[?1u\x1b[?0u\x1b[?0u");

    /* A full stack evicts the oldest entry, and invalid requests do not opt in. */
    feed(ansi, "\x1b[>1u");
    for (int i = 0; i < 16; ++i)
        feed(ansi, "\x1b[>0u");
    feed(ansi, "\x1b[<15u\x1b[=1;4u\x1b[>1:2u\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u");
    feed(ansi, "\x1b[>1u\x1b[?1049h\x1b[>1u\x1b" "c\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u");
    feed(ansi, "\x1b[?1049h\x1b[?u\x1b[?1049l");
    expect_keyboard_output(ansi, "\x1b[?0u");
    feed(ansi, "\x1b[>1u");
    terminal_begin_input(ansi, false);
    feed(ansi, "\x1b[?u");
    expect_keyboard_output(ansi, "\x1b[?0u");

    terminal_begin_input(other, true);
    feed(other, "\x1b[>1u\x1b[?u");
    CHECK(terminal_key(other, VTERM_KEY_UP, VTERM_MOD_NONE));
    expect_keyboard_output(other, "\x1b" "A");
    terminal_set_mode(other, TERMINAL_MODE_ANSI);
    feed(other, "\x1b[>1u\x1b[?u");
    expect_keyboard_output(other, "\x1b[?1u");
    terminal_destroy(ansi);
    terminal_destroy(other);
}

int main(void)
{
    CHECK(!terminal_create(1, 1, NULL, NULL));
    CHECK(!terminal_create(1000000000, 1000000000, NULL, NULL));
    test_text_and_color();
    test_callbacks_and_screens();
    test_output();
    test_vt52();
    test_session_modes();
    test_kitty_keyboard();
    puts("terminal model tests passed");
    return EXIT_SUCCESS;
}
