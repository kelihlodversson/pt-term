/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_AES_LOOP_H
#define PTTERM_AES_LOOP_H

#include <stdbool.h>
#include <libaes.h>

typedef struct AesLoop AesLoop;
typedef void (*AesIoHandler)(int32_t fd, uint16_t revents, void *data);
typedef void (*AesEventHandler)(uint32_t events, const struct EVNT_MULTI_OUTPUT *output,
                                const uint8_t *message, void *data);

AesLoop *aes_loop_create(AESGLOBAL *aes);
void aes_loop_destroy(AesLoop *loop);

/* The session owns the descriptor. Unwatch it before closing it. Handlers
 * run once per wait and should perform only bounded, nonblocking work. */
bool aes_loop_watch(AesLoop *loop, int32_t fd, uint16_t events,
                    AesIoHandler handler, void *data);
bool aes_loop_set_events(AesLoop *loop, int32_t fd, uint16_t events);
bool aes_loop_unwatch(AesLoop *loop, int32_t fd);

/* The loop supplies MU_IO and its descriptor array. The event handler runs
 * before I/O handlers. The message buffer is borrowed for that call only.
 * Handlers may change watches but must not step or destroy the loop. */
int32_t aes_loop_step(AesLoop *loop, uint32_t events, const struct EVNT_MULTI_OPTS *options,
                      AesEventHandler handler, void *data);

#endif
