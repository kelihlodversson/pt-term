/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdio.h>
#include <stdlib.h>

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

int main(void)
{
#ifdef PTTERM_NATIVE_GEM
    const char *error = check_gem();

    if (error) {
        fprintf(stderr, "pt/Term: %s\n", error);
        return EXIT_FAILURE;
    }
#endif
    return puts("pt/Term SDK build probe") == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
}
