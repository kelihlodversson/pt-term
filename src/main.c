/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    return puts("pt/Term SDK build probe") == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
}
