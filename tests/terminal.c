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
    terminal_set_vt52(terminal, true);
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

int main(void)
{
    CHECK(!terminal_create(1, 1, NULL, NULL));
    CHECK(!terminal_create(1000000000, 1000000000, NULL, NULL));
    test_text_and_color();
    test_callbacks_and_screens();
    test_output();
    test_vt52();
    puts("terminal model tests passed");
    return EXIT_SUCCESS;
}
