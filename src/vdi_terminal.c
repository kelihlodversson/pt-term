/* SPDX-License-Identifier: GPL-3.0-only */

#include <libvdi_driver.h>

#include "vdi_terminal.h"

enum {
    V_GTEXT = 8, VS_COLOR = 14, VST_COLOR = 22, VSF_COLOR = 25,
    VSWR_MODE = 32, VQT_ATTRIBUTES = 38, VST_ALIGNMENT = 39,
    V_OPNVWK = 100, V_CLSVWK = 101, VSF_PERIMETER = 104, VST_EFFECTS = 106,
    VR_RECFL = 114, VST_MAP_MODE = 236,
    TEXT_PEN = 1, FILL_PEN = 2,
    TRANSPARENT = 2, TOP_ALIGNED = 5, MAP_UTF16 = 3,
    TEXT_BOLD = 1, TEXT_ITALIC = 4, TEXT_UNDERLINE = 8
};

typedef struct {
    uint32_t foreground, background, glyph;
    short effects;
    bool strike;
} RenderCell;

static void call(short handle, short function, const short *words, short word_count,
                 const short *points, short point_count)
{
    short control[VDI_CNTRLMAX] = {function, point_count, 0, word_count, 0, 0, handle};
    short result[4];
    VDIPB pb = {control, words, points, result, NULL};

    vdi(&pb);
}

static void attribute(short handle, short function, short value)
{
    call(handle, function, &value, 1, NULL, 0);
}

bool vdi_terminal_open(VdiTerminal *view, AESGLOBAL *aes)
{
    short parent = mt_graf_surface_handle(aes);
    if (!parent)
        return false;

    short settings[11] = {1, 1, 1, 1, 1, 1, TEXT_PEN, 1, 1, FILL_PEN, 2};
    short control[VDI_CNTRLMAX] = {V_OPNVWK, 0, 0, 11, 0, 0, parent};
    short values[45], points[12];
    VDIPB pb = {control, settings, NULL, values, points};

    if (vdi_call(&pb) < 0 || !control[6])
        return false;
    view->handle = control[6];

    control[0] = VQT_ATTRIBUTES;
    control[3] = 0;
    if (vdi_call(&pb) < 0 || control[2] != 2 || points[2] <= 0 || points[3] <= 0) {
        vdi_terminal_close(view);
        return false;
    }
    view->cell_width = points[2];
    view->cell_height = points[3];
    view->cursor_visible = true;
    view->repaint_all = true;

    call(view->handle, VST_ALIGNMENT, (short[]){0, TOP_ALIGNED}, 2, NULL, 0);
    attribute(view->handle, VST_MAP_MODE, MAP_UTF16);
    attribute(view->handle, VSWR_MODE, TRANSPARENT);
    attribute(view->handle, VSF_PERIMETER, 0);
    return true;
}

void vdi_terminal_close(VdiTerminal *view)
{
    if (view->handle) {
        call(view->handle, V_CLSVWK, NULL, 0, NULL, 0);
        view->handle = 0;
    }
}

static int clamp(int value, int lower, int upper)
{
    return value < lower ? lower : value > upper ? upper : value;
}

bool vdi_terminal_layout(VdiTerminal *view, const GRECT *work)
{
    int cols = clamp((work->g_w - 2 * VDI_TERMINAL_PADDING) / view->cell_width, 2, TERMINAL_MAX_COLS);
    int rows = clamp((work->g_h - 2 * VDI_TERMINAL_PADDING) / view->cell_height, 1,
                     clamp(TERMINAL_MAX_CELLS / cols, 1, TERMINAL_MAX_ROWS));
    bool resized = rows != view->rows || cols != view->cols;

    view->rows = rows;
    view->cols = cols;
    view->repaint_all = true;
    return resized;
}

static int damage(VTermRect rect, void *data)
{
    VdiTerminal *view = data;

    if (view->dirty_start >= view->dirty_end || rect.start_row < view->dirty_start)
        view->dirty_start = rect.start_row;
    if (rect.end_row > view->dirty_end)
        view->dirty_end = rect.end_row;
    return 1;
}

static int move_rect(VTermRect dest, VTermRect src, void *data)
{
    /* Repaint both ranges from libvterm, including after surface recreation. */
    damage(src, data);
    return damage(dest, data);
}

static int move_cursor(VTermPos pos, VTermPos old, int visible, void *data)
{
    VdiTerminal *view = data;

    view->cursor_visible = visible != 0;
    damage((VTermRect){.start_row = old.row, .end_row = old.row + 1}, data);
    return damage((VTermRect){.start_row = pos.row, .end_row = pos.row + 1}, data);
}

static int set_property(VTermProp property, VTermValue *value, void *data)
{
    VdiTerminal *view = data;

    if (property == VTERM_PROP_CURSORVISIBLE) {
        view->cursor_visible = value->boolean != 0;
        view->repaint_all = true;
    }
    return 1;
}

const VTermScreenCallbacks vdi_terminal_callbacks = {
    .damage = damage,
    .moverect = move_rect,
    .movecursor = move_cursor,
    .settermprop = set_property,
};

static uint32_t rgb(const Terminal *terminal, VTermColor color)
{
    terminal_color_rgb(terminal, &color);
    return (uint32_t)color.rgb.red << 16 | (uint32_t)color.rgb.green << 8 | color.rgb.blue;
}

static void set_pen(short handle, short pen, uint32_t color)
{
    short words[] = {pen, ((color >> 16) * 1000 + 127) / 255,
                     (((color >> 8) & 255) * 1000 + 127) / 255,
                     ((color & 255) * 1000 + 127) / 255};
    call(handle, VS_COLOR, words, 4, NULL, 0);
}

static void fill(short handle, uint32_t color, int x, int y, int width, int height)
{
    short bounds[] = {x, y, x + width - 1, y + height - 1};

    set_pen(handle, FILL_PEN, color);
    call(handle, VR_RECFL, NULL, 0, bounds, 2);
}

static RenderCell render_cell(const Terminal *terminal, int row, int col)
{
    VTermScreenCell cell;
    RenderCell result = {.foreground = 0xf0f0f0};

    if (terminal_cell(terminal, (VTermPos){row, col}, &cell)) {
        result.foreground = rgb(terminal, cell.attrs.reverse ? cell.bg : cell.fg);
        result.background = rgb(terminal, cell.attrs.reverse ? cell.fg : cell.bg);
        if (!cell.attrs.conceal && cell.chars[0] != UINT32_MAX) {
            result.effects = (cell.attrs.bold ? TEXT_BOLD : 0) |
                             (cell.attrs.italic ? TEXT_ITALIC : 0) |
                             (cell.attrs.underline ? TEXT_UNDERLINE : 0);
            result.strike = cell.attrs.strike;
            result.glyph = cell.chars[0] ? cell.chars[0] :
                           result.effects & TEXT_UNDERLINE || result.strike ? ' ' : 0;
        }
    }
    return result;
}

static int append_glyph(short *words, uint32_t glyph)
{
    if (glyph <= 0xffff) {
        words[0] = (short)glyph;
        return 1;
    }
    glyph -= 0x10000;
    words[0] = (short)(0xd800 + (glyph >> 10));
    words[1] = (short)(0xdc00 + (glyph & 1023));
    return 2;
}

static void draw_row(const VdiTerminal *view, const Terminal *terminal, int row, int x, int y)
{
    RenderCell cells[TERMINAL_MAX_COLS];
    short glyphs[2 * TERMINAL_MAX_COLS];

    for (int col = 0; col < view->cols; ++col)
        cells[col] = render_cell(terminal, row, col);

    for (int col = 0; col < view->cols;) {
        int start = col++;
        while (col < view->cols && cells[col].background == cells[start].background)
            ++col;
        fill(view->handle, cells[start].background, x + start * view->cell_width, y,
             (col - start) * view->cell_width, view->cell_height);
    }

    for (int col = 0; col < view->cols;) {
        int start = col++;
        const RenderCell *style = &cells[start];
        if (!style->glyph)
            continue;
        int count = append_glyph(glyphs, style->glyph);
        while (col < view->cols && cells[col].glyph &&
               cells[col].foreground == style->foreground && cells[col].effects == style->effects &&
               cells[col].strike == style->strike) {
            count += append_glyph(&glyphs[count], cells[col].glyph);
            ++col;
        }
        short point[] = {x + start * view->cell_width, y};
        set_pen(view->handle, TEXT_PEN, style->foreground);
        attribute(view->handle, VST_EFFECTS, style->effects);
        call(view->handle, V_GTEXT, glyphs, count, point, 1);
        if (style->strike)
            fill(view->handle, style->foreground, point[0], y + view->cell_height / 2,
                 (col - start) * view->cell_width, 1);
    }

    VTermPos cursor = terminal_cursor(terminal);
    if (view->cursor_visible && row == cursor.row && cursor.col >= 0 && cursor.col < view->cols)
        fill(view->handle, cells[cursor.col].foreground, x + cursor.col * view->cell_width,
             y + view->cell_height - 2, view->cell_width, 2);
}

void vdi_terminal_draw(VdiTerminal *view, const Terminal *terminal, short window, AESGLOBAL *aes)
{
    AES_WINDOW_SCOPE scope = {0};
    GRECT work;

    if (!view->repaint_all && view->dirty_start >= view->dirty_end)
        return;
    if (!mt_wind_get_grect(window, WF_WORKXYWH, &work, aes) || work.g_w <= 0 || work.g_h <= 0 ||
        !mt_wind_draw_begin(window, &scope, aes))
        return;

    int start = view->repaint_all ? 0 : clamp(view->dirty_start, 0, view->rows);
    int end = view->repaint_all ? view->rows : clamp(view->dirty_end, start, view->rows);

    if (view->repaint_all)
        fill(view->handle, 0, work.g_x, work.g_y, work.g_w, work.g_h);
    for (int row = start; row < end; ++row)
        draw_row(view, terminal, row, work.g_x + VDI_TERMINAL_PADDING, work.g_y + VDI_TERMINAL_PADDING + row * view->cell_height);
    if (mt_wind_draw_end(&scope, aes)) {
        view->repaint_all = false;
        view->dirty_start = view->dirty_end = 0;
    }
}
