/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_AV_START_H
#define PTTERM_AV_START_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <aes_tosrun_abi.h>

enum { PTTERM_PATH_MAX = 260 };

static inline bool ptterm_va_start_unwrap(const uint8_t **message, size_t *size, uint32_t *token)
{
    *token = 0;
    if (!*size || **message)
        return true;
    if (*size < PTOS_TOSRUN_PREFIX_BYTES)
        return false;
    *token = ptos_tosrun_token(*message);
    if (!*token)
        return false;
    *message += PTOS_TOSRUN_PREFIX_BYTES;
    *size -= PTOS_TOSRUN_PREFIX_BYTES;
    return true;
}

static inline const char *ptterm_va_start_program(uint32_t name, const uint8_t *message, size_t size)
{
    if (!size || !*message)
        return NULL;
    const uint8_t *end = memchr(message, 0, size < PTTERM_PATH_MAX ? size : PTTERM_PATH_MAX);
    if (!end)
        return NULL;

    const uint8_t *counts = end + 1;
    size_t remaining = size - (size_t)(counts - message);
    if (name == PTOS_VA_START)
        return remaining ? NULL : (const char *)message;
    if (name != PTOS_VA_STARTVE || remaining < PTOS_VA_STARTVE_COUNTS)
        return NULL;

    size_t tail_size = (counts[0] << 8) | counts[1];
    unsigned argc = (counts[2] << 8) | counts[3];
    const uint8_t *tail = counts + PTOS_VA_STARTVE_COUNTS;
    remaining -= PTOS_VA_STARTVE_COUNTS;
    if (tail_size > remaining || !argc)
        return NULL;
    if (tail_size) {
        unsigned count = *tail;
        if (count < 127) {
            if (tail_size != count + 1 || memchr(tail + 1, 0, count))
                return NULL;
        } else if (count != 127 || tail_size < 2 ||
                   memchr(tail + 1, 0, tail_size - 1) != tail + tail_size - 1) {
            return NULL;
        }
    }
    const uint8_t *argument = tail + tail_size;
    remaining -= tail_size;
    for (unsigned i = 0; i < argc; ++i) {
        const uint8_t *next = memchr(argument, 0, remaining);
        if (!next)
            return NULL;
        remaining -= (size_t)(next + 1 - argument);
        argument = next + 1;
    }
    if (remaining)
        return NULL;
    return (const char *)message;
}

#endif
