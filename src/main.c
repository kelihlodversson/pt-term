/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "terminal.h"

#ifdef PTTERM_NATIVE_GEM
#include <libaes.h>
#include <libvdi_display.h>

static const char *check_gem(void)
{
    AESGLOBAL aes = {0};
    VDI_DISPLAY_METRICS display;
    OBJECT *dialog = NULL;
    const char *error = NULL;

    if (mt_appl_init(&aes) < 0)
        return "could not initialize AES";

    if (vdi_display_metrics(&display) != 0)
        error = "could not query the VDI display";
    else if (!mt_rsrc_load("PTTERM.RSC", &aes))
        error = "could not load PTTERM.RSC";
    else {
        if (!mt_rsrc_gaddr(R_TREE, 0, &dialog, &aes) || !dialog || dialog->ob_type != G_BOX)
            error = "could not find the pt/Term dialog";
        if (!mt_rsrc_free(&aes) && !error)
            error = "could not release PTTERM.RSC";
    }

    if (!mt_appl_exit(&aes) && !error)
        error = "could not exit AES";
    return error;
}
#endif

static bool check_terminal(void)
{
    static const char query[] = "A\x1b[6n";
    static const char reply[] = "\x1b[1;2R";
    Terminal *terminal = terminal_create(24, 80, NULL, NULL);
    VTermScreenCell cell;
    const char *output;
    bool ok;

    if (!terminal)
        return false;
    ok = terminal_feed(terminal, query, sizeof(query) - 1) &&
         terminal_cell(terminal, (VTermPos){0, 0}, &cell) && cell.chars[0] == 'A' &&
         terminal_output(terminal, &output) == sizeof(reply) - 1 &&
         memcmp(output, reply, sizeof(reply) - 1) == 0;
    terminal_destroy(terminal);
    return ok;
}

int main(void)
{
#ifdef PTTERM_NATIVE_GEM
    const char *error = check_gem();

    if (error) {
        fprintf(stderr, "pt/Term: %s\n", error);
        return EXIT_FAILURE;
    }
#endif
    if (!check_terminal()) {
        fputs("pt/Term: terminal engine check failed\n", stderr);
        return EXIT_FAILURE;
    }
    return puts("pt/Term SDK build probe") == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
}
