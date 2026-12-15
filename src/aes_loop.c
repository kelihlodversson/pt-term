/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdlib.h>

#include <gemerror.h>

#include "aes_loop.h"

/* AES uses two poll slots when waiting for input and messages. */
enum { MAX_WATCHES = PTOS_POLL_MAX - 2 };

typedef struct {
    int32_t fd;
    uint16_t events;
    AesIoHandler handler;
    void *data;
    uint64_t generation;
} Watch;

typedef struct {
    Watch *watch;
    uint64_t generation;
} ReadyWatch;

struct AesLoop {
    AESGLOBAL *aes;
    uint64_t generation;
    Watch watches[MAX_WATCHES];
    PTOS_POLLFD fds[MAX_WATCHES];
    ReadyWatch snapshot[MAX_WATCHES];
    uint8_t *message;
    size_t message_capacity;
};

AesLoop *aes_loop_create(AESGLOBAL *aes)
{
    AesLoop *loop = calloc(1, sizeof(*loop));
    if (loop)
        loop->aes = aes;
    return loop;
}

void aes_loop_destroy(AesLoop *loop)
{
    free(loop->message);
    free(loop);
}

static Watch *find_watch(AesLoop *loop, int32_t fd)
{
    for (size_t i = 0; i < MAX_WATCHES; ++i) {
        Watch *watch = &loop->watches[i];
        if (watch->handler && watch->fd == fd)
            return watch;
    }
    return NULL;
}

bool aes_loop_watch(AesLoop *loop, int32_t fd, uint16_t events,
                    AesIoHandler handler, void *data)
{
    if (fd < 0 || !handler || find_watch(loop, fd))
        return false;

    for (size_t i = 0; i < MAX_WATCHES; ++i) {
        Watch *watch = &loop->watches[i];
        if (!watch->handler) {
            *watch = (Watch){fd, events, handler, data, ++loop->generation};
            return true;
        }
    }
    return false;
}

bool aes_loop_set_events(AesLoop *loop, int32_t fd, uint16_t events)
{
    Watch *watch = find_watch(loop, fd);
    if (!watch)
        return false;
    watch->events = events;
    return true;
}

bool aes_loop_unwatch(AesLoop *loop, int32_t fd)
{
    Watch *watch = find_watch(loop, fd);
    if (!watch)
        return false;
    watch->handler = NULL;
    return true;
}

static size_t snapshot_watches(AesLoop *loop)
{
    size_t count = 0;
    for (size_t i = 0; i < MAX_WATCHES; ++i) {
        Watch *watch = &loop->watches[i];
        if (!watch->handler)
            continue;
        loop->fds[count] = (PTOS_POLLFD){watch->fd, watch->events, 0};
        loop->snapshot[count++] = (ReadyWatch){watch, watch->generation};
    }
    return count;
}

static int32_t read_message(AesLoop *loop, size_t size)
{
    if (size > loop->message_capacity) {
        uint8_t *buffer = realloc(loop->message, size);
        if (!buffer)
            return ENSMEM;
        loop->message = buffer;
        loop->message_capacity = size;
    }

    int32_t count = mt_appl_read(size ? loop->message : NULL, size, loop->aes);
    if (count < 0)
        return count;
    return (size_t)count == size ? 0 : EMSGSIZE;
}

int32_t aes_loop_step(AesLoop *loop, uint32_t events, const struct EVNT_MULTI_OPTS *options,
                      AesEventHandler handler, void *data)
{
    struct EVNT_MULTI_OPTS wait = options ? *options : (struct EVNT_MULTI_OPTS){0};
    struct EVNT_MULTI_OUTPUT output = {0};
    int32_t message_error = 0;

    wait.fd_count = snapshot_watches(loop);
    wait.fds = wait.fd_count ? loop->fds : NULL;
    events &= ~MU_IO;
    if (wait.fd_count)
        events |= MU_IO;
    int32_t ready = mt_evnt_multi(events, &wait, &output, loop->aes);
    if (ready <= 0)
        return ready;

    const uint8_t *message = NULL;
    if (ready & MU_MESAG) {
        message_error = read_message(loop, output.message.size);
        if (message_error < 0)
            ready &= ~MU_MESAG;
        else if (output.message.size)
            message = loop->message;
    }
    if (ready && handler)
        handler((uint32_t)ready, &output, message, data);

    if (ready & MU_IO) {
        for (size_t i = 0; i < wait.fd_count; ++i) {
            const ReadyWatch *snapshot = &loop->snapshot[i];
            const PTOS_POLLFD *fd = &loop->fds[i];
            Watch *watch = snapshot->watch;

            /* Earlier handlers can close a session and reuse its descriptor. */
            if (fd->revents && watch->handler && watch->generation == snapshot->generation)
                watch->handler(fd->fd, fd->revents, watch->data);
        }
    }

    return message_error < 0 && message_error != EAGAIN ? message_error : ready;
}
