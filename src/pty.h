/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef PTTERM_PTY_H
#define PTTERM_PTY_H

#include <stdbool.h>
#include <sys/types.h>

#include "terminal.h"

typedef struct Pty Pty;

typedef struct {
    const char *path;
    char *const *argv;
    char *const *envp; /* NULL inherits the parent's environment. */
    const char *cwd;  /* NULL inherits the parent's directory. */
    const char *term; /* NULL uses "dumb" until pt/Term has its own terminfo. */
    int rows, cols;
} PtyLaunch;

typedef enum {
    PTY_START_PARENT,
    PTY_START_SESSION,
    PTY_START_TERMINAL,
    PTY_START_STDIO,
    PTY_START_DIRECTORY,
    PTY_START_EXEC
} PtyStartStage;

typedef struct {
    PtyStartStage stage;
    int error;
} PtyStartError;

/* The terminal is borrowed. The caller must own child waits and call the
 * backend from one thread. Start waits for exec or a setup error. */
Pty *pty_start(Terminal *terminal, const PtyLaunch *launch, PtyStartError *error);
int pty_fd(const Pty *pty);
pid_t pty_pid(const Pty *pty);

/* Add the returned interests on the master to the caller's poll set.
 * Service ready events without blocking. Omit a master with no interests. */
short pty_events(const Pty *pty);
bool pty_service(Pty *pty, short revents);
bool pty_resize(Pty *pty, int rows, int cols);
bool pty_eof(const Pty *pty);

/* Return 1 once with the child's wait status, 0 while pending or after it
 * was reported, and -1 on a wait error. Continue reading until pty_eof(). */
int pty_reap(Pty *pty, int *status);

/* Close the master to hang up the slave. The child stays waitable. */
void pty_hangup(Pty *pty);

/* Dispose of the session and terminate an unreaped live child. */
void pty_close(Pty *pty);

#endif
