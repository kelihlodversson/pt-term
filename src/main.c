/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "terminal.h"

#ifdef PTTERM_NATIVE_GEM
#include <gemerror.h>

#include "aes_app.h"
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
    if (!check_terminal()) {
        fputs("pt/Term: terminal engine check failed\n", stderr);
        return EXIT_FAILURE;
    }
#ifdef PTTERM_NATIVE_GEM
    AesApp app;
    const char *error = aes_app_open(&app);
    int status = EXIT_SUCCESS;

    if (error) {
        fprintf(stderr, "pt/Term: %s\n", error);
        status = EXIT_FAILURE;
    }
    while (app.running) {
        int32_t events = aes_app_step(&app, -1);
        if (events < 0 && events != EINTR) {
            fprintf(stderr, "pt/Term: AES event wait failed (%ld)\n", (long)events);
            status = EXIT_FAILURE;
            break;
        }
    }
    aes_app_close(&app);
    return status;
#else
    return puts("pt/Term SDK build probe") == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
#endif
}
