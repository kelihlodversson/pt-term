/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_VDI_TERMINAL_H
#define PTTERM_VDI_TERMINAL_H

#include <libaes.h>

#include "terminal.h"

enum { VDI_TERMINAL_PADDING = 8 };

typedef struct {
    short handle;
    short cell_width, cell_height;
    int rows, cols;
    int dirty_start, dirty_end;
    bool repaint_all, cursor_visible;
} VdiTerminal;

extern const VTermScreenCallbacks vdi_terminal_callbacks;

bool vdi_terminal_open(VdiTerminal *view, AESGLOBAL *aes);
void vdi_terminal_close(VdiTerminal *view);
bool vdi_terminal_layout(VdiTerminal *view, const GRECT *work);
void vdi_terminal_draw(VdiTerminal *view, const Terminal *terminal, short window, AESGLOBAL *aes);

#endif
