/* SPDX-License-Identifier: GPL-3.0-only */

#include <mint/mintbind.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "aes_loop.h"
#include "av_start.h"

enum { WAIT_MS = 50, WAIT_STEPS = 100 };

typedef struct {
    short peer;
    bool answered;
    char slave[PTTERM_SLAVE_PATH_MAX];
} Reply;

static short start_terminal(AESGLOBAL *aes)
{
    const char *path, *const *argv, *const *envp;
    char terminal[PTTERM_PATH_MAX];
    size_t dir_length = 0;
    short pid;

    if (!mt_shel_readve(&path, &argv, &envp, aes))
        return -1;
    for (size_t i = 0; path[i]; ++i)
        if (path[i] == ':' || path[i] == '/' || path[i] == '\\')
            dir_length = i + 1;
    if (dir_length + sizeof("PTTERM.PRG") > sizeof(terminal))
        return -1;
    memcpy(terminal, path, dir_length);
    memcpy(terminal + dir_length, "PTTERM.PRG", sizeof("PTTERM.PRG"));

    const char empty_tail[] = {0};
    pid = mt_shel_write(SWM_LAUNCHNOW, GEMAPP, SHW_PARALLEL, terminal, empty_tail, aes);
    if (pid <= 0)
        return -1;

    /* AES IDs and process IDs are distinct. Wait for this specific instance. */
    const char *selector = (const char *)(uintptr_t)(0xffff0000u | (uint16_t)pid);
    for (unsigned i = 0; i < WAIT_STEPS; ++i) {
        short id = mt_appl_find(selector, aes);
        if (id > 0)
            return id;
        mt_evnt_timer(WAIT_MS, aes);
    }
    return -1;
}

static void receive_reply(uint32_t events, const struct EVNT_MULTI_OUTPUT *output,
                          const uint8_t *message, void *data)
{
    Reply *reply = data;
    const struct AES_MESSAGE_INFO *info = &output->message;

    if (!(events & MU_MESAG) || info->sender != reply->peer || info->name != PTTERM_AV_STARTED)
        return;
    reply->answered = true;
    if (info->size > 0 && info->size <= sizeof(reply->slave) &&
        memchr(message, 0, info->size) == message + info->size - 1 &&
        !strncmp((const char *)message, "V:/dev/pts/", sizeof("V:/dev/pts/") - 1))
        memcpy(reply->slave, message, info->size);
}

static bool request_terminal(AesLoop *loop, AESGLOBAL *aes, short peer,
                             const char *program, Reply *reply)
{
    const struct EVNT_MULTI_OPTS pause = {.milliseconds = WAIT_MS};

    *reply = (Reply){.peer = peer};
    if (mt_appl_write(peer, PTTERM_VA_START, (const uint8_t *)program,
                      strlen(program) + 1, aes) < 0)
        return false;
    for (unsigned i = 0; i < WAIT_STEPS && !reply->answered; ++i)
        if (aes_loop_step(loop, MU_MESAG | MU_TIMER, &pause, receive_reply, reply) < 0)
            break;
    if (reply->answered)
        return true;
    (void)mt_appl_write(peer, PTTERM_VA_START, NULL, 0, aes);
    return false;
}

static gemdos_fd_t claim_terminal(AESGLOBAL *aes, AesLoop *loop, const char *program)
{
    short peer = mt_appl_find("PTTERM", aes);
    Reply reply;

    if (peer <= 0 || !request_terminal(loop, aes, peer, program, &reply) || !*reply.slave) {
        peer = start_terminal(aes);
        if (peer <= 0 || !request_terminal(loop, aes, peer, program, &reply) || !*reply.slave)
            return -1;
    }

    gemdos_fd_t slave = Fopen(reply.slave, O_RDWR);
    if (slave < 0)
        (void)mt_appl_write(peer, PTTERM_VA_START, NULL, 0, aes);
    return slave;
}

int main(int argc, char **argv)
{
    AESGLOBAL aes = {0};
    extern char **environ;

    if (argc < 2 || !*argv[1] || strlen(argv[1]) >= PTTERM_PATH_MAX) {
        fputs("Usage: PTCALL.APP program [arguments]\n", stderr);
        return EXIT_FAILURE;
    }
    if (!getenv("TERM") && setenv("TERM", "dumb", 0) < 0) {
        perror("pt/Term TERM");
        return EXIT_FAILURE;
    }
    if (mt_appl_init(&aes) <= 0) {
        fputs("pt/Term launcher could not initialize AES\n", stderr);
        return EXIT_FAILURE;
    }
    AesLoop *loop = aes_loop_create(&aes);
    gemdos_fd_t slave = loop ? claim_terminal(&aes, loop, argv[1]) : -1;
    if (loop)
        aes_loop_destroy(loop);
    mt_appl_exit(&aes);
    if (slave < 0) {
        fputs("pt/Term launcher could not obtain a terminal\n", stderr);
        return EXIT_FAILURE;
    }

    for (gemdos_fd_t fd = 0; fd < 3; ++fd) {
        if (fd != slave && Fforce(fd, slave) < 0) {
            fputs("pt/Term launcher could not redirect standard I/O\n", stderr);
            return EXIT_FAILURE;
        }
    }
    if (slave > 2)
        Fclose(slave);
    execve(argv[1], argv + 1, environ);
    perror(argv[1]);
    return 127;
}
