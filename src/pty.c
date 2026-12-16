/* SPDX-License-Identifier: GPL-3.0-only */

#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "pty.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

struct Pty {
    Terminal *terminal;
    int master;
    pid_t child;
    bool eof;
    bool write_closed;
    char input[4096];
    size_t input_offset;
    size_t input_length;
};

static bool window_size(struct winsize *size, int rows, int cols)
{
    if (rows < 1 || rows > USHRT_MAX || cols < 1 || cols > USHRT_MAX) {
        errno = EINVAL;
        return false;
    }
    *size = (struct winsize){.ws_row = (unsigned short)rows, .ws_col = (unsigned short)cols};
    return true;
}

static char **child_environment(const PtyLaunch *launch, char **term_entry)
{
    char *const *source = launch->envp ? launch->envp : environ;
    const char *term = launch->term ? launch->term : "dumb";
    size_t count = 0;
    size_t length = strlen(term);
    size_t next = 0;
    char **result;

    while (source && source[count])
        count++;
    result = calloc(count + 2, sizeof(*result));
    if (!result)
        return NULL;
    *term_entry = malloc(sizeof("TERM=") + length);
    if (!*term_entry) {
        int error = errno;
        free(result);
        errno = error;
        return NULL;
    }
    memcpy(*term_entry, "TERM=", sizeof("TERM=") - 1);
    memcpy(*term_entry + sizeof("TERM=") - 1, term, length + 1);
    for (size_t i = 0; i < count; i++)
        if (strncmp(source[i], "TERM=", sizeof("TERM=") - 1) != 0)
            result[next++] = source[i];
    result[next] = *term_entry;
    return result;
}

static int open_master(char path[PATH_MAX])
{
    int fd = posix_openpt(O_RDWR | O_NOCTTY);
    int flags, status, error;

    if (fd < 0)
        return -1;
    flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || grantpt(fd) < 0 || unlockpt(fd) < 0)
        goto failure;

    status = ptsname_r(fd, path, PATH_MAX);
    if (!status)
        return fd;
    if (status > 0)
        errno = status;

failure:
    error = errno;
    close(fd);
    errno = error;
    return -1;
}

static _Noreturn void child_failed(int report, PtyStartStage stage)
{
    PtyStartError error = {.stage = stage, .error = errno};
    ssize_t result;

    do {
        result = write(report, &error, sizeof(error));
    } while (result < 0 && errno == EINTR);
    _exit(127);
}

static void close_child_fds(long limit)
{
#ifdef __linux__
    if (close_range(4, UINT_MAX, 0) == 0)
        return;
#endif
    for (int fd = 4; fd < limit; fd++)
        close(fd);
}

static void child_signals(int report)
{
    const int reset[] = {SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGTERM, SIGCHLD,
                         SIGTSTP, SIGTTIN, SIGTTOU, SIGWINCH};
    struct sigaction action = {.sa_handler = SIG_DFL};

    sigemptyset(&action.sa_mask);
    for (size_t i = 0; i < sizeof(reset) / sizeof(*reset); i++)
        if (sigaction(reset[i], &action, NULL) < 0)
            child_failed(report, PTY_START_SESSION);
    if (sigprocmask(SIG_SETMASK, &action.sa_mask, NULL) < 0)
        child_failed(report, PTY_START_SESSION);
}

static _Noreturn void run_child(int report, int master, const char *path,
                                const PtyLaunch *launch, char *const *env,
                                const struct winsize *size, long limit)
{
    int slave;
    sigset_t blocked;

    close(master);
    if (setsid() < 0)
        child_failed(report, PTY_START_SESSION);
    slave = open(path, O_RDWR | O_NOCTTY);
    if (slave < 0 || ioctl(slave, TIOCSCTTY, 0) < 0)
        child_failed(report, PTY_START_TERMINAL);
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGTTOU);
    if (sigprocmask(SIG_BLOCK, &blocked, NULL) < 0 ||
        tcsetpgrp(slave, getpgrp()) < 0 || ioctl(slave, TIOCSWINSZ, size) < 0)
        child_failed(report, PTY_START_TERMINAL);

    for (int fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++)
        if (dup2(slave, fd) < 0)
            child_failed(report, PTY_START_STDIO);
    if (slave > STDERR_FILENO)
        close(slave);

    /* Keep a single close-on-exec setup pipe after closing inherited files. */
    if (report != 3 && dup2(report, 3) < 0)
        child_failed(report, PTY_START_STDIO);
    if (fcntl(3, F_SETFD, FD_CLOEXEC) < 0)
        child_failed(3, PTY_START_STDIO);
    close_child_fds(limit);
    child_signals(3);
    if (launch->cwd && chdir(launch->cwd) < 0)
        child_failed(3, PTY_START_DIRECTORY);
    execve(launch->path, launch->argv, env);
    child_failed(3, PTY_START_EXEC);
}

static bool wait_for_exec(int fd, PtyStartError *error)
{
    char *bytes = (char *)error;
    size_t received = 0;

    while (received < sizeof(*error)) {
        ssize_t count = read(fd, bytes + received, sizeof(*error) - received);

        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0) {
            *error = (PtyStartError){.stage = PTY_START_PARENT, .error = errno};
            return false;
        }
        if (!count) {
            if (!received)
                return true;
            *error = (PtyStartError){.stage = PTY_START_PARENT, .error = EIO};
            return false;
        }
        received += (size_t)count;
    }
    return false;
}

Pty *pty_start(Terminal *terminal, const PtyLaunch *launch, PtyStartError *error)
{
    PtyStartError result = {.stage = PTY_START_PARENT, .error = EINVAL};
    struct winsize size;
    char path[PATH_MAX];
    int report[2] = {-1, -1};
    char *term_entry = NULL;
    char **env = NULL;
    Pty *pty = NULL;
    long limit;

    if (!terminal || !launch || !launch->path || !launch->argv || !launch->argv[0] ||
        !window_size(&size, launch->rows, launch->cols))
        goto done;
    env = child_environment(launch, &term_entry);
    if (!env)
        goto parent_failed;
    pty = calloc(1, sizeof(*pty));
    if (!pty)
        goto parent_failed;
    pty->child = -1;
    pty->master = open_master(path);
    if (pty->master < 0 || pipe(report) < 0)
        goto parent_failed;

    if (report[1] <= STDERR_FILENO) {
        int fd = fcntl(report[1], F_DUPFD_CLOEXEC, 3);
        if (fd < 0)
            goto parent_failed;
        close(report[1]);
        report[1] = fd;
    }
    limit = sysconf(_SC_OPEN_MAX);
    if (limit < 4)
        limit = 1024;
    if (limit > INT_MAX)
        limit = INT_MAX;

    pty->child = fork();
    if (pty->child < 0)
        goto parent_failed;
    if (!pty->child) {
        close(report[0]);
        run_child(report[1], pty->master, path, launch, env, &size, limit);
    }
    close(report[1]);
    report[1] = -1;
    if (!wait_for_exec(report[0], &result))
        goto done;

    result.error = 0;
    pty->terminal = terminal;
    terminal_begin_input(terminal, false);
    goto done;

parent_failed:
    result.error = errno;
done:
    for (size_t i = 0; i < sizeof(report) / sizeof(*report); i++)
        if (report[i] >= 0)
            close(report[i]);
    free(term_entry);
    free(env);
    if (result.error) {
        pty_close(pty);
        pty = NULL;
    }
    if (error)
        *error = result;
    errno = result.error;
    return pty;
}

int pty_fd(const Pty *pty)
{
    return pty->master;
}

pid_t pty_pid(const Pty *pty)
{
    return pty->child;
}

short pty_events(const Pty *pty)
{
    const char *bytes;
    short interests = 0;

    if (!pty->eof && !pty->input_length)
        interests |= POLLIN;
    if (!pty->write_closed && terminal_output(pty->terminal, &bytes))
        interests |= POLLOUT;
    return interests;
}

static bool write_output(Pty *pty)
{
    const char *bytes;
    size_t length = terminal_output(pty->terminal, &bytes);
    ssize_t count;

    if (!length || pty->write_closed)
        return true;
    do {
        count = write(pty->master, bytes, length);
    } while (count < 0 && errno == EINTR);
    if (count >= 0) {
        terminal_output_consume(pty->terminal, (size_t)count);
        return true;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK)
        return true;
    if (errno != EIO && errno != EPIPE)
        return false;

    pty->write_closed = true;
    return true;
}

static bool read_input(Pty *pty, short revents)
{
    ssize_t count;

    do {
        count = read(pty->master, pty->input, sizeof(pty->input));
    } while (count < 0 && errno == EINTR);
    if (count > 0) {
        pty->input_offset = 0;
        pty->input_length = (size_t)count;
        return true;
    }

    /* Linux reports EIO when the slave closes. BSD hosts return EOF. */
    if (!count || errno == EIO ||
        ((revents & POLLHUP) && (errno == EAGAIN || errno == EWOULDBLOCK))) {
        pty->eof = pty->write_closed = true;
        if (terminal_end_input(pty->terminal))
            return true;
        errno = EIO;
        return false;
    }
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

static bool feed_input(Pty *pty)
{
    while (pty->input_length) {
        size_t consumed;

        if (pty->write_closed) {
            const char *bytes;
            size_t length;
            while ((length = terminal_output(pty->terminal, &bytes)))
                terminal_output_consume(pty->terminal, length);
        }
        if (!terminal_feed_ready(pty->terminal, pty->input + pty->input_offset,
                                 pty->input_length, &consumed)) {
            errno = EIO;
            return false;
        }
        if (!consumed)
            break;
        pty->input_offset += consumed;
        pty->input_length -= consumed;
        if (!pty->write_closed)
            break;
    }
    return true;
}

bool pty_service(Pty *pty, short revents)
{
    if (revents & POLLNVAL) {
        errno = EBADF;
        return false;
    }
    if ((revents & (POLLOUT | POLLHUP | POLLERR)) && !write_output(pty))
        return false;
    if (pty->input_length && !feed_input(pty))
        return false;
    if (!pty->eof && !pty->input_length && (revents & (POLLIN | POLLHUP | POLLERR))) {
        if (!read_input(pty, revents) || !feed_input(pty))
            return false;
    }
    return true;
}

bool pty_resize(Pty *pty, int rows, int cols)
{
    struct winsize size;
    return window_size(&size, rows, cols) && ioctl(pty->master, TIOCSWINSZ, &size) == 0;
}

bool pty_eof(const Pty *pty)
{
    return pty->eof;
}

int pty_reap(Pty *pty, int *status)
{
    pid_t result;

    if (pty->child < 0)
        return 0;
    do {
        result = waitpid(pty->child, status, WNOHANG);
    } while (result < 0 && errno == EINTR);
    if (!result)
        return 0;
    if (result > 0 || errno == ECHILD)
        pty->child = -1;
    return result > 0 ? 1 : -1;
}

void pty_hangup(Pty *pty)
{
    if (pty->master >= 0)
        close(pty->master);
    pty->master = -1;
    if (pty->terminal && !pty->eof)
        terminal_end_input(pty->terminal);
    pty->input_length = 0;
    pty->eof = pty->write_closed = true;
}

void pty_close(Pty *pty)
{
    if (!pty)
        return;
    pty_hangup(pty);
    if (pty_reap(pty, NULL) == 0 && pty->child > 0) {
        kill(pty->child, SIGKILL);
        while (waitpid(pty->child, NULL, 0) < 0 && errno == EINTR)
            ;
    }
    free(pty);
}
