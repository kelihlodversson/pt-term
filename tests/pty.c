/* SPDX-License-Identifier: GPL-3.0-only */

#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "pty.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s (errno %d)\n", __FILE__, __LINE__, #condition, errno); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

enum { BURST_COUNT = 1000 };

typedef struct {
    Terminal *terminal;
    Pty *pty;
    int wait_status;
    bool reaped;
} Session;

static char fixture[PATH_MAX];

static void write_all(int fd, const char *bytes, size_t length)
{
    while (length) {
        ssize_t count = write(fd, bytes, length);
        if (count < 0 && errno == EINTR)
            continue;
        CHECK(count > 0);
        bytes += count;
        length -= (size_t)count;
    }
}

static void title(const char *text)
{
    write_all(STDOUT_FILENO, "\033]2;", 4);
    write_all(STDOUT_FILENO, text, strlen(text));
    write_all(STDOUT_FILENO, "\a", 1);
}

static void signal_title(int signal_number)
{
    int saved = errno;
    if (signal_number == SIGWINCH)
        (void)write(STDOUT_FILENO, "\033]2;WINCH\a", sizeof("\033]2;WINCH\a") - 1);
    else
        (void)write(STDOUT_FILENO, "\033]2;INT\a", sizeof("\033]2;INT\a") - 1);
    errno = saved;
}

static void hangup_exit(int signal_number)
{
    (void)signal_number;
    _exit(17);
}

static void signal_handler(int signal_number, void (*handler)(int))
{
    struct sigaction action = {.sa_handler = handler};
    sigemptyset(&action.sa_mask);
    CHECK(sigaction(signal_number, &action, NULL) == 0);
}

static ssize_t read_retry(int fd, void *bytes, size_t length)
{
    ssize_t count;
    do {
        count = read(fd, bytes, length);
    } while (count < 0 && errno == EINTR);
    return count;
}

static void fixture_stdio(void)
{
    CHECK(isatty(0) && isatty(1) && isatty(2));
    CHECK(getsid(0) == getpid() && getpgrp() == getpid());
    CHECK(tcgetpgrp(0) == getpgrp());
}

static int interactive_fixture(void)
{
    struct winsize size;
    struct termios canonical, raw;
    char directory[PATH_MAX];
    char line[64];
    const char *term = getenv("TERM");
    const char *cwd = getenv("EXPECT_CWD");
    const char *closed = getenv("EXPECT_CLOSED");

    fixture_stdio();
    CHECK(term && strcmp(term, "pt-term-fixture") == 0);
    CHECK(cwd && getcwd(directory, sizeof(directory)) && strcmp(directory, cwd) == 0);
    if (closed) {
        CHECK(fcntl(atoi(closed), F_GETFD) == -1 && errno == EBADF);
    }
    CHECK(ioctl(0, TIOCGWINSZ, &size) == 0 && size.ws_row == 24 && size.ws_col == 80);
    CHECK(tcgetattr(0, &canonical) == 0 && (canonical.c_lflag & ICANON));
    signal_handler(SIGWINCH, signal_title);
    signal_handler(SIGINT, signal_title);
    title("READY");

    for (;;) {
        ssize_t length = read_retry(0, line, sizeof(line) - 1);
        CHECK(length > 0);
        line[length] = '\0';
        if (strcmp(line, "raw\n") == 0) {
            char byte;
            raw = canonical;
            cfmakeraw(&raw);
            CHECK(tcsetattr(0, TCSANOW, &raw) == 0);
            title("RAW");
            CHECK(read_retry(0, &byte, 1) == 1 && byte == 'Z');
            CHECK(tcsetattr(0, TCSANOW, &canonical) == 0);
            title("BYTE");
        } else if (strcmp(line, "size\n") == 0) {
            CHECK(ioctl(0, TIOCGWINSZ, &size) == 0 && size.ws_row == 36 && size.ws_col == 100);
            title("SIZE");
        } else if (strcmp(line, "exit\n") == 0) {
            title("FINAL");
            return 7;
        } else {
            CHECK(line[length - 1] == '\n');
            line[length - 1] = '\0';
            title(line);
        }
    }
}

static int job_fixture(void)
{
    pid_t job;
    int status;

    fixture_stdio();
    signal_handler(SIGTTOU, SIG_IGN);
    job = fork();
    CHECK(job >= 0);
    if (job == 0) {
        CHECK(setpgid(0, 0) == 0);
        for (;;)
            pause();
    }

    CHECK(setpgid(job, job) == 0);
    CHECK(tcsetpgrp(0, job) == 0);
    title("FOREGROUND");
    CHECK(waitpid(job, &status, WUNTRACED) == job);
    CHECK(WIFSTOPPED(status) && WSTOPSIG(status) == SIGTSTP);

    CHECK(tcsetpgrp(0, getpgrp()) == 0);
    CHECK(kill(job, SIGCONT) == 0);
    CHECK(kill(job, SIGTERM) == 0);
    CHECK(waitpid(job, &status, 0) == job);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM);
    title("STOPPED");
    return 0;
}

static int burst_fixture(void)
{
    static const char request[] = "\033[6n";
    static const char reply[] = "\033[1;1R";
    struct termios options;
    char requests[BURST_COUNT * (sizeof(request) - 1)];
    char bytes[257];
    size_t received = 0;
    const size_t total = BURST_COUNT * (sizeof(reply) - 1);

    CHECK(tcgetattr(0, &options) == 0);
    cfmakeraw(&options);
    CHECK(tcsetattr(0, TCSANOW, &options) == 0);
    for (size_t i = 0; i < sizeof(requests); i += sizeof(request) - 1)
        memcpy(requests + i, request, sizeof(request) - 1);
    write_all(1, requests, sizeof(requests));

    while (received < total) {
        ssize_t count = read_retry(0, bytes, sizeof(bytes));
        CHECK(count > 0 && (size_t)count <= total - received);
        for (ssize_t i = 0; i < count; i++, received++)
            CHECK(bytes[i] == reply[received % (sizeof(reply) - 1)]);
    }
    title("REPLIES");
    return 0;
}

static Session start(const char *mode, char *const *env, const char *cwd)
{
    char *args[] = {fixture, (char *)mode, NULL};
    PtyLaunch launch = {
        .path = fixture, .argv = args, .envp = env, .cwd = cwd,
        .term = "pt-term-fixture", .rows = 24, .cols = 80
    };
    PtyStartError error;
    Session session = {.terminal = terminal_create(24, 80, NULL, NULL)};

    CHECK(session.terminal);
    session.pty = pty_start(session.terminal, &launch, &error);
    if (!session.pty)
        fprintf(stderr, "Could not start %s, stage %d, error %s\n",
                mode, error.stage, strerror(error.error));
    CHECK(session.pty);
    CHECK(fcntl(pty_fd(session.pty), F_GETFL) & O_NONBLOCK);
    CHECK(fcntl(pty_fd(session.pty), F_GETFD) & FD_CLOEXEC);
    return session;
}

static void close_session(Session *session)
{
    pty_close(session->pty);
    terminal_destroy(session->terminal);
}

static void tick(Session *const *sessions, size_t count)
{
    struct pollfd fds[2];
    int result;

    CHECK(count > 0 && count <= sizeof(fds) / sizeof(*fds));
    for (size_t i = 0; i < count; i++) {
        short interests = pty_events(sessions[i]->pty);
        fds[i] = (struct pollfd){
            .fd = interests ? pty_fd(sessions[i]->pty) : -1,
            .events = interests
        };
    }

    do {
        result = poll(fds, (nfds_t)count, 25);
    } while (result < 0 && errno == EINTR);
    CHECK(result >= 0);
    for (size_t i = 0; i < count; i++) {
        Session *session = sessions[i];
        if (fds[i].revents)
            CHECK(pty_service(session->pty, fds[i].revents));
        result = pty_reap(session->pty, &session->wait_status);
        CHECK(result >= 0 && !(result == 1 && session->reaped));
        if (result == 1)
            session->reaped = true;
    }
}

static void wait_for(Session *session, Session *other, const char *expected)
{
    Session *sessions[] = {session, other};

    for (int i = 0; i < 240; i++) {
        if (strcmp(terminal_title(session->terminal), expected) == 0)
            return;
        if (pty_eof(session->pty))
            break;
        tick(sessions, other ? 2 : 1);
    }
    fprintf(stderr, "Expected PTY title %s, got %s\n", expected, terminal_title(session->terminal));
    exit(EXIT_FAILURE);
}

static void send_keys(Session *session, const char *text)
{
    for (; *text; text++)
        CHECK(terminal_unichar(session->terminal, (unsigned char)*text, VTERM_MOD_NONE));
    CHECK(pty_events(session->pty) & POLLOUT);
}

static void wait_exit(Session *session, const char *last_title, int result)
{
    Session *sessions[] = {session};
    for (int i = 0; i < 240 && !(session->reaped && pty_eof(session->pty)); i++)
        tick(sessions, 1);
    CHECK(session->reaped && pty_eof(session->pty) && pty_events(session->pty) == 0);
    CHECK(WIFEXITED(session->wait_status) && WEXITSTATUS(session->wait_status) == result);
    CHECK(strcmp(terminal_title(session->terminal), last_title) == 0);
    CHECK(pty_reap(session->pty, NULL) == 0);
}

static void test_interactive(void)
{
    char path[PATH_MAX];
    char cwd[PATH_MAX + sizeof("EXPECT_CWD=")];
    char closed[64];
    char *env[] = {"TERM=wrong", cwd, closed, "TERM=also-wrong", NULL};
    int inherited = open("/dev/null", O_RDONLY);

    CHECK(inherited >= 0);
    CHECK(realpath("/tmp", path));
    CHECK(snprintf(cwd, sizeof(cwd), "EXPECT_CWD=%s", path) > 0);
    CHECK(snprintf(closed, sizeof(closed), "EXPECT_CLOSED=%d", inherited) > 0);
    Session first = start("interactive", env, path);
    Session second = start("interactive", env, path);
    close(inherited);

    CHECK(pty_fd(first.pty) != pty_fd(second.pty));
    wait_for(&first, &second, "READY");
    wait_for(&second, &first, "READY");
    CHECK(!(pty_events(first.pty) & POLLOUT));
    send_keys(&first, "first");
    send_keys(&second, "second\r");
    wait_for(&second, &first, "second");
    CHECK(strcmp(terminal_title(first.terminal), "READY") == 0);
    send_keys(&first, "\r");
    wait_for(&first, &second, "first");

    send_keys(&second, "raw\r");
    wait_for(&second, &first, "RAW");
    send_keys(&second, "Z");
    wait_for(&second, &first, "BYTE");
    CHECK(!pty_resize(first.pty, 0, 100) && errno == EINVAL);
    CHECK(pty_resize(first.pty, 36, 100));
    wait_for(&first, &second, "WINCH");
    send_keys(&first, "size\r");
    wait_for(&first, &second, "SIZE");
    send_keys(&first, "\003");
    wait_for(&first, &second, "INT");

    send_keys(&first, "exit\r");
    send_keys(&second, "exit\r");
    wait_exit(&first, "FINAL", 7);
    wait_exit(&second, "FINAL", 7);
    close_session(&first);
    close_session(&second);
}

static void test_start_failures(void)
{
    Terminal *terminal = terminal_create(24, 80, NULL, NULL);
    char *args[] = {fixture, "exit", NULL};
    PtyLaunch launch = {.path = fixture, .argv = args, .rows = 24, .cols = 80};
    PtyStartError error;

    CHECK(terminal);
    launch.cwd = "/pt-term-test-directory-does-not-exist";
    CHECK(!pty_start(terminal, &launch, &error));
    CHECK(error.stage == PTY_START_DIRECTORY && error.error == ENOENT);
    launch.cwd = NULL;
    launch.path = "/pt-term-test-program-does-not-exist";
    CHECK(!pty_start(terminal, &launch, &error));
    CHECK(error.stage == PTY_START_EXEC && error.error == ENOENT);
    CHECK(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    terminal_destroy(terminal);
}

static void test_job_control(void)
{
    Session session = start("job", NULL, NULL);

    wait_for(&session, NULL, "FOREGROUND");
    send_keys(&session, "\032");
    wait_exit(&session, "STOPPED", 0);
    close_session(&session);
}

static void test_backpressure(void)
{
    Session session = start("burst", NULL, NULL);

    wait_exit(&session, "REPLIES", 0);
    close_session(&session);
}

static void test_hangup(void)
{
    Session session = start("hangup", NULL, NULL);

    wait_for(&session, NULL, "HANGUP");
    pty_hangup(session.pty);
    CHECK(pty_fd(session.pty) == -1);
    wait_exit(&session, "HANGUP", 17);
    close_session(&session);
}

static void test_close_live_child(void)
{
    Session session = start("sleep", NULL, NULL);
    pid_t child = pty_pid(session.pty);

    wait_for(&session, NULL, "SLEEP");
    close_session(&session);
    CHECK(waitpid(child, NULL, WNOHANG) == -1 && errno == ECHILD);
}

static void test_descriptor_zero(void)
{
    int saved = dup(STDIN_FILENO);

    CHECK(saved >= 0 && close(STDIN_FILENO) == 0);
    Session session = start("emit", NULL, NULL);
    CHECK(pty_fd(session.pty) == 0);
    wait_exit(&session, "EMIT", 0);
    close_session(&session);
    CHECK(dup2(saved, STDIN_FILENO) == STDIN_FILENO && close(saved) == 0);
}

static void test_high_descriptor(void)
{
#ifdef __linux__
    const int threshold = 32768;
    struct rlimit limits;
    int *fds;
    int count = 0;

    if (getrlimit(RLIMIT_NOFILE, &limits) < 0 || limits.rlim_cur < (rlim_t)(threshold + 16))
        return;

    fds = calloc(threshold, sizeof(*fds));
    CHECK(fds);
    while (count < threshold) {
        int fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);

        if (fd < 0)
            break;
        fds[count++] = fd;
        if (fd >= threshold)
            break;
    }
    if (count && fds[count - 1] >= threshold) {
        Session session = start("emit", NULL, NULL);
        CHECK(pty_fd(session.pty) > 32767);
        while (count)
            close(fds[--count]);
        wait_exit(&session, "EMIT", 0);
        close_session(&session);
        puts("PTY descriptor above 32767 passed");
    }
    while (count)
        close(fds[--count]);
    free(fds);
#endif
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        alarm(10);
        if (strcmp(argv[1], "interactive") == 0)
            return interactive_fixture();
        if (strcmp(argv[1], "job") == 0)
            return job_fixture();
        if (strcmp(argv[1], "burst") == 0)
            return burst_fixture();
        if (strcmp(argv[1], "hangup") == 0) {
            signal_handler(SIGHUP, hangup_exit);
            title("HANGUP");
            for (;;)
                pause();
        }
        if (strcmp(argv[1], "sleep") == 0) {
            title("SLEEP");
            for (;;)
                pause();
        }
        CHECK(strcmp(argv[1], "emit") == 0);
        title("EMIT");
        return 0;
    }

    CHECK(argc == 1 && realpath(argv[0], fixture));
    test_start_failures();
    test_interactive();
    test_job_control();
    test_backpressure();
    test_hangup();
    test_close_live_child();
    test_descriptor_zero();
    test_high_descriptor();
    CHECK(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    puts("PTY tests passed");
    return 0;
}
