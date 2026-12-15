/* SPDX-License-Identifier: GPL-3.0-only */

#include <mint/mintbind.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "aes_app.h"

#define VERIFY(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "pt/Term AES+MU_IO probe failed at line %d: %s\n", __LINE__, #condition); \
        return false; \
    } \
} while (0)

enum { RECORD_NAME = 0x10403020, EMPTY_NAME = 0x10403021 };
static uint8_t record[300];

typedef struct {
    unsigned calls;
    int32_t fd;
    uint16_t revents;
    char byte;
} IoResult;

typedef struct {
    AesLoop *loop;
    int32_t fd;
    int32_t replacement_fd;
    IoResult *replacement;
    unsigned calls;
    bool ok;
} MessageResult;

static void pipe_event(int32_t fd, uint16_t revents, void *data)
{
    IoResult *result = data;

    ++result->calls;
    result->fd = fd;
    result->revents = revents;
    if ((revents & PTOS_POLLIN) && read(fd, &result->byte, 1) != 1)
        result->byte = 0;
}

static void message_event(uint32_t events, const struct EVNT_MULTI_OUTPUT *output,
                          const uint8_t *message, void *data)
{
    MessageResult *result = data;

    ++result->calls;
    result->ok = events == (MU_MESAG | MU_TIMER | MU_IO);
    if (result->calls == 1) {
        result->ok = result->ok && output->message.name == RECORD_NAME &&
                     output->message.size == sizeof(record) &&
                     memcmp(message, record, sizeof(record)) == 0 &&
                     aes_loop_unwatch(result->loop, result->fd) &&
                     close(result->fd) == 0 &&
                     Fforce(result->fd, result->replacement_fd) == 0 &&
                     aes_loop_watch(result->loop, result->fd, PTOS_POLLIN,
                                    pipe_event, result->replacement);
    } else {
        result->ok = result->ok && output->message.name == EMPTY_NAME &&
                     output->message.size == 0 && !message;
    }
}

static bool check_wait(void)
{
    AESGLOBAL aes = {0};
    struct EVNT_MULTI_OPTS options = {.milliseconds = 0};
    enum { HIGH_FD = 40000 };
    gemdos_fd_t first[2], second[2], ended[2], next[2];
    IoResult old = {0}, replacement = {0}, incoming = {0}, hung_up = {0}, invalid = {0};

    short id = mt_appl_init(&aes);
    VERIFY(id >= 0);
    AesLoop *loop = aes_loop_create(&aes);
    VERIFY(loop);
    VERIFY(Fpipe(first) == 0 && Fpipe(second) == 0 && Fpipe(ended) == 0 && Fpipe(next) == 0);
    VERIFY(Fforce(HIGH_FD, first[0]) == 0 && close(first[0]) == 0);

    MessageResult messages = {.loop = loop, .fd = HIGH_FD, .replacement_fd = next[0],
                              .replacement = &replacement};
    VERIFY(aes_loop_watch(loop, HIGH_FD, PTOS_POLLIN, pipe_event, &old));
    VERIFY(aes_loop_watch(loop, second[0], 0, pipe_event, &incoming));
    VERIFY(aes_loop_set_events(loop, second[0], PTOS_POLLIN));
    VERIFY(aes_loop_watch(loop, ended[0], 0, pipe_event, &hung_up));
    VERIFY(close(ended[1]) == 0);
    VERIFY(aes_loop_watch(loop, ended[1], 0, pipe_event, &invalid));
    VERIFY(write(first[1], "A", 1) == 1 && write(second[1], "B", 1) == 1 &&
           write(next[1], "C", 1) == 1);

    for (size_t i = 0; i < sizeof(record); ++i)
        record[i] = (uint8_t)i;
    VERIFY(mt_appl_write(id, RECORD_NAME, record, sizeof(record), &aes) == 0);
    VERIFY(mt_appl_write(id, EMPTY_NAME, NULL, 0, &aes) == 0);
    VERIFY(aes_loop_step(loop, MU_MESAG | MU_TIMER, &options, message_event, &messages) ==
          (MU_MESAG | MU_TIMER | MU_IO));
    VERIFY(messages.calls == 1 && messages.ok && !old.calls && !replacement.calls);
    VERIFY(incoming.calls == 1 && incoming.byte == 'B' && incoming.fd == second[0]);
    VERIFY(hung_up.calls == 1 && (hung_up.revents & PTOS_POLLHUP));
    VERIFY(invalid.calls == 1 && (invalid.revents & PTOS_POLLNVAL));
    VERIFY(aes_loop_unwatch(loop, ended[0]) && aes_loop_unwatch(loop, ended[1]));

    VERIFY(aes_loop_step(loop, MU_MESAG | MU_TIMER, &options, message_event, &messages) ==
          (MU_MESAG | MU_TIMER | MU_IO));
    VERIFY(messages.calls == 2 && messages.ok && replacement.calls == 1 &&
           replacement.fd == HIGH_FD && replacement.byte == 'C');
    VERIFY(aes_loop_step(loop, MU_MESAG | MU_TIMER, &options, NULL, NULL) == MU_TIMER);
    VERIFY(write(next[1], "D", 1) == 1);
    VERIFY(aes_loop_step(loop, MU_MESAG, NULL, NULL, NULL) == MU_IO);
    VERIFY(replacement.calls == 2 && replacement.byte == 'D');
    VERIFY(aes_loop_unwatch(loop, HIGH_FD) && aes_loop_unwatch(loop, second[0]));
    VERIFY(aes_loop_step(loop, MU_TIMER | MU_IO, &options, NULL, NULL) == MU_TIMER);

    VERIFY(close(HIGH_FD) == 0 && close(first[1]) == 0);
    VERIFY(close(next[0]) == 0 && close(next[1]) == 0);
    VERIFY(close(second[0]) == 0 && close(second[1]) == 0 && close(ended[0]) == 0);
    aes_loop_destroy(loop);
    VERIFY(mt_appl_exit(&aes));
    return true;
}

static bool send_words(AESGLOBAL *aes, short peer, const short words[8])
{
    uint8_t message[16];

    for (size_t i = 0; i < 8; ++i) {
        message[2 * i] = (uint16_t)words[i] >> 8;
        message[2 * i + 1] = (uint8_t)words[i];
    }
    return mt_appl_write(peer, (uint16_t)words[0], message, sizeof(message), aes) == 0;
}

static bool check_app(AesApp *app)
{
    GRECT bounds, current;

    VERIFY(mt_wind_get_grect(app->window, WF_CURRXYWH, &bounds, &app->aes));
    VERIFY(send_words(&app->aes, app->id, (short[8]){MN_SELECTED, app->id, 0, 3, 8}));
    for (int i = 0; i < 16 && !app->show_about; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(app->show_about);

    VERIFY(send_words(&app->aes, app->id, (short[8]){WM_SIZED, app->id, 0, app->window,
                                     bounds.g_x, bounds.g_y, bounds.g_w - 8, bounds.g_h}));
    for (int i = 0; i < 16; ++i) {
        VERIFY(aes_app_step(app, 0) >= 0);
        VERIFY(mt_wind_get_grect(app->window, WF_CURRXYWH, &current, &app->aes));
        if (current.g_w == bounds.g_w - 8)
            break;
    }
    VERIFY(current.g_w == bounds.g_w - 8);

    VERIFY(send_words(&app->aes, app->id, (short[8]){WM_CLOSED, app->id, 0, app->window}));
    for (int i = 0; i < 16 && app->running; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(!app->running);
    return true;
}

static bool check_packaged_program(void)
{
    AESGLOBAL aes = {0};
    char tail[128] = {0};
    short window = 0, peer = -1;
    struct EVNT_MULTI_OPTS options = {.milliseconds = 20};
    struct EVNT_MULTI_OUTPUT output;

    VERIFY(mt_appl_init(&aes) >= 0);
    SHELW launch = {.newcmd = "C:\\PTTERM\\PTTERM.PRG"};
    short pid = mt_shel_write(SWM_LAUNCHNOW | SW_DEFDIR, GEMAPP, SHW_PARALLEL,
                             &launch, tail, &aes);
    VERIFY(pid > 0);
    for (int i = 0; i < 250; ++i) {
        short owner;
        peer = mt_appl_find("PTTERM  ", &aes);
        if (peer >= 0 && mt_wind_get(0, WF_TOP, &window, &owner, NULL, NULL, &aes) &&
            window > 0 && owner == peer)
            break;
        window = 0;
        VERIFY(mt_evnt_multi(MU_TIMER, &options, &output, &aes) == MU_TIMER);
    }
    VERIFY(window > 0);
    VERIFY(send_words(&aes, peer, (short[8]){WM_CLOSED, aes.ap_id, 0, window}));
    VERIFY(Pwaitpid(pid, 0, NULL) == ((long)pid << 16));
    VERIFY(mt_appl_exit(&aes));
    return true;
}

int main(void)
{
    if (!check_wait())
        return EXIT_FAILURE;

    AesApp app;
    const char *error = aes_app_open(&app);
    if (error)
        fprintf(stderr, "pt/Term AES+MU_IO probe failed: %s\n", error);
    bool ok = !error && check_app(&app);
    aes_app_close(&app);
    if (!ok || !check_packaged_program())
        return EXIT_FAILURE;
    return puts("pt/Term AES+MU_IO probe passed") == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
}
