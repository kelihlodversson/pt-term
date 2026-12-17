/* SPDX-License-Identifier: GPL-3.0-only */

#include <mint/mintbind.h>
#include <mint/poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gemerror.h>
#include <libvdi_driver.h>
#include <pty_abi.h>

#if __has_include(<job_control.h>)
#include <job_control.h>
#include <mintsignal.h>
#include <ptos_process.h>
#endif

#include "aes_app.h"
#include "av_start.h"

#define VERIFY(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "pt/Term AES+MU_IO probe failed at line %d: %s\n", __LINE__, #condition); \
        return false; \
    } \
} while (0)

enum { RECORD_NAME = 0x10403020, EMPTY_NAME = 0x10403021 };
static uint8_t record[300];
static const char launch_probe_path[] = "C:\\PTTERM\\PROBE.TTP";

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

static bool expect_pty_output(AesApp *app, gemdos_fd_t slave, const char *expected)
{
    char bytes[16];
    size_t length = strlen(expected);
    size_t received = 0;

    VERIFY(length <= sizeof(bytes));
    for (int i = 0; i < 16 && received < length; ++i) {
        int32_t events = aes_app_step(app, 0);
        VERIFY(events >= 0);
        long count = Fread(slave, length - received, bytes + received);
        VERIFY(count > 0 || count == EAGAIN);
        if (count > 0)
            received += (size_t)count;
    }
    VERIFY(received == length && !memcmp(bytes, expected, length));
    return true;
}

static bool set_raw(gemdos_fd_t slave)
{
    struct ptos_termios term;

    VERIFY(Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCGETS) == 0);
    term.iflag = term.oflag = term.lflag = 0;
    term.cc[PTOS_PTY_VMIN] = 1;
    term.cc[PTOS_PTY_VTIME] = 0;
    return Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS) == 0;
}

static short window_pixel(short handle, short x, short y)
{
    short control[VDI_CNTRLMAX] = {105, 1, 0, 0, 0, 0, handle};
    short points[] = {x, y}, pens[2];
    VDIPB pb = {control, NULL, points, pens, NULL};

    return vdi_call(&pb) == 0 && control[4] == 2 ? pens[1] : -1;
}

static bool check_drawn_cells(AesApp *app)
{
    AesSession *session = app->sessions;
    GRECT work;
    AES_WINDOW_SCOPE scope = {0};

    VERIFY(mt_wind_get_grect(session->window, WF_WORKXYWH, &work, &app->aes));
    VERIFY(mt_wind_draw_begin(session->window, &scope, &app->aes));
    int x = work.g_x + VDI_TERMINAL_PADDING, y = work.g_y + VDI_TERMINAL_PADDING;
    short background = window_pixel(session->view.handle, work.g_x + 1, work.g_y + 1);
    short colored = window_pixel(session->view.handle, x + session->view.cell_width + 1, y + 1);
    int ink = 0;
    bool readable = true;

    for (int dy = 0; dy < session->view.cell_height; ++dy) {
        for (int dx = 0; dx < session->view.cell_width; ++dx) {
            short pen = window_pixel(session->view.handle, x + dx, y + dy);
            readable = readable && pen >= 0;
            ink += pen != background;
        }
    }
    VERIFY(mt_wind_draw_end(&scope, &app->aes));
    VERIFY(readable && background >= 0 && colored >= 0 && colored != background);
    VERIFY(ink > 0 && ink < session->view.cell_width * session->view.cell_height);
    return true;
}

static bool check_window_modes(AesApp *app)
{
    enum { TERMINAL = 10, ENCODING = 11, MODE_AUTO = 14, ANSI = 15, VT52 = 16,
           CHARSET_AUTO = 17, ATARI_ST = 19 };
    AesSession *first = app->sessions;
    VTermScreenCell cell;

    VERIFY(send_words(&app->aes, app->id, (short[8]){MN_SELECTED, app->id, 0, TERMINAL, ANSI}));
    VERIFY(send_words(&app->aes, app->id, (short[8]){MN_SELECTED, app->id, 0, ENCODING, ATARI_ST}));
    for (int i = 0; i < 16 && terminal_encoding(first->terminal) != TERMINAL_ENCODING_ATARI_ST; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(terminal_mode(first->terminal) == TERMINAL_MODE_ANSI &&
           terminal_encoding(first->terminal) == TERMINAL_ENCODING_ATARI_ST);
    VERIFY((app->menu[ANSI].ob_state & OS_CHECKED) && (app->menu[ATARI_ST].ob_state & OS_CHECKED));

    VERIFY(mt_appl_write(app->id, PTOS_VA_START, (const uint8_t *)launch_probe_path,
                         sizeof(launch_probe_path), &app->aes) == 0);
    for (int i = 0; i < 16 && app->sessions == first; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    AesSession *second = app->sessions;
    VERIFY(second != first && second->next == first);
    VERIFY(terminal_mode(second->terminal) == TERMINAL_MODE_AUTO &&
           terminal_encoding(second->terminal) == TERMINAL_ENCODING_AUTO);
    VERIFY((app->menu[MODE_AUTO].ob_state & OS_CHECKED) &&
           (app->menu[CHARSET_AUTO].ob_state & OS_CHECKED));
    VERIFY(send_words(&app->aes, app->id, (short[8]){MN_SELECTED, app->id, 0, TERMINAL, VT52}));
    for (int i = 0; i < 16 && terminal_mode(second->terminal) != TERMINAL_MODE_ATARI_VT52; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(terminal_mode(second->terminal) == TERMINAL_MODE_ATARI_VT52 &&
           terminal_mode(first->terminal) == TERMINAL_MODE_ANSI);
    VERIFY((app->menu[VT52].ob_state & OS_CHECKED) && !(app->menu[ANSI].ob_state & OS_CHECKED));

    gemdos_fd_t slave = Fopen(native_pty_slave_path(second->pty), O_RDWR | O_NONBLOCK);
    static const char atari[] = "\x1bY!!\x1b" "31\x81";
    VERIFY(slave >= 0 && set_raw(slave) && Fwrite(slave, sizeof(atari) - 1, atari) == sizeof(atari) - 1);
    for (int i = 0; i < 16; ++i) {
        VERIFY(aes_app_step(app, 0) >= 0);
        VERIFY(terminal_cell(second->terminal, (VTermPos){1, 1}, &cell));
        if (cell.chars[0] == 0xfc)
            break;
    }
    VERIFY(cell.chars[0] == 0xfc && VTERM_COLOR_IS_INDEXED(&cell.fg) && cell.fg.indexed.idx == 1);
    native_pty_key(second->pty, 0x82);
    VERIFY(expect_pty_output(app, slave, "\x82"));
    short window = second->window;
    VERIFY(Fclose(slave) == 0 &&
           send_words(&app->aes, app->id, (short[8]){WM_CLOSED, app->id, 0, window}));
    for (int i = 0; i < 16 && app->sessions != first; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(app->sessions == first && (app->menu[ANSI].ob_state & OS_CHECKED) &&
           (app->menu[ATARI_ST].ob_state & OS_CHECKED));
    puts("Per-window terminal mode and encoding probe passed");
    return true;
}

static bool check_native_pty(AesApp *app)
{
    AesSession *session = app->sessions;
    static const char query[] = "A\x1b[48;2;15;60;220m \x1b[0m\x1b[1;2H\x1b[6n";
    struct ptos_winsize winsize;
    VTermScreenCell cell;
    char final_output[1100] = {0};

    char path[32];
    strcpy(path, native_pty_slave_path(session->pty));
    VERIFY(native_pty_slave_opened(session->pty) == 0);
    gemdos_fd_t slave = Fopen(path, O_RDWR | O_NONBLOCK);
    VERIFY(slave >= 0);
    VERIFY(native_pty_slave_opened(session->pty) == 1);
    VERIFY(Fcntl(slave, (long)(uintptr_t)&winsize, PTOS_TIOCGWINSZ) == 0 &&
           winsize.rows == session->view.rows && winsize.cols == session->view.cols);
    VERIFY(set_raw(slave));

    VERIFY(Fwrite(slave, sizeof(query) - 1, query) == sizeof(query) - 1);
    int32_t events = aes_app_step(app, 0);
    VERIFY(events >= 0 && (events & MU_IO));
    VERIFY(terminal_cell(session->terminal, (VTermPos){0, 0}, &cell) && cell.chars[0] == 'A');
    VERIFY(expect_pty_output(app, slave, "\x1b[1;2R"));

    VERIFY(check_drawn_cells(app));
    VERIFY(check_window_modes(app));

    static const char kitty[] = "\x1b[>1u\x1b[?u";
    static const char pop[] = "\x1b[<u\x1b[?u";
    VERIFY(Fwrite(slave, sizeof(kitty) - 1, kitty) == sizeof(kitty) - 1);
    VERIFY(expect_pty_output(app, slave, "\x1b[?1u"));
    /* Test the same Atari keypad scan with and without a text byte. */
    native_pty_aes_key(session->pty, 0x6d31, 0);
    native_pty_aes_key(session->pty, 0x6d00, 0);
    native_pty_key(session->pty, '\x1b');
    VERIFY(expect_pty_output(app, slave, "1\x1b[57400u\x1b[27u"));
    VERIFY(Fwrite(slave, sizeof(pop) - 1, pop) == sizeof(pop) - 1);
    VERIFY(expect_pty_output(app, slave, "\x1b[?0u"));
    native_pty_key(session->pty, '\x1b');
    VERIFY(expect_pty_output(app, slave, "\x1b"));

    VERIFY(send_words(&app->aes, app->id, (short[8]){MN_SELECTED, app->id, 0, 3, 8}));
    for (int i = 0; i < 16 && !app->show_about; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(app->show_about && (app->about[0].ob_state & OS_OUTLINED));

    native_pty_key(session->pty, 'q');
    VERIFY(expect_pty_output(app, slave, "q"));
    events = aes_app_step(app, 0);
    VERIFY(events >= 0 && !(events & MU_IO));

    /* Leave more than one master read pending when the slave closes. */
    memcpy(final_output + sizeof(final_output) - 3, "\r\nZ", 3);
    VERIFY(Fwrite(slave, sizeof(final_output), final_output) == sizeof(final_output));
    VERIFY(Fclose(slave) == 0);
    for (int i = 0; i < 16 && native_pty_active(session->pty); ++i) {
        events = aes_app_step(app, 0);
        VERIFY(events >= 0 && (events & MU_IO));
    }
    VERIFY(!session->pty && !strcmp(session->title, "pt/Term - PTY disconnected"));
    VERIFY(terminal_cell(session->terminal, (VTermPos){1, 0}, &cell) && cell.chars[0] == 'Z');
    VERIFY(Fopen(path, O_RDWR | O_NONBLOCK) < 0);
    events = aes_app_step(app, 0);
    VERIFY(events >= 0 && !(events & MU_IO));
    return true;
}

#ifdef PTOS_JOB_GETSID
static volatile unsigned terminal_signals;

static void catch_terminal_signal(long signal)
{
    terminal_signals |= 1U << signal;
}

static bool wait_terminal_signals(unsigned signals)
{
    for (int i = 0; i < 100 && (terminal_signals & signals) != signals; ++i) {
        long result = Fpoll_time64(NULL, 0, 20);
        VERIFY(result == 0 || result == EINTR);
    }
    return (terminal_signals & signals) == signals;
}

static bool probe_terminal_signals(void)
{
    VERIFY(Psignal(MINT_SIGINT, catch_terminal_signal) >= 0);
    VERIFY(Psignal(MINT_SIGTSTP, catch_terminal_signal) >= 0);
    VERIFY(Psignal(MINT_SIGWINCH, catch_terminal_signal) >= 0);
    VERIFY(Psignal(MINT_SIGHUP, catch_terminal_signal) >= 0);
    VERIFY(Fwrite(1, 4, "\033[HR") == 4);
    VERIFY(wait_terminal_signals((1U << MINT_SIGINT) | (1U << MINT_SIGTSTP) | (1U << MINT_SIGWINCH)));
    VERIFY(Fwrite(1, 4, "\033[HS") == 4);
    return wait_terminal_signals(1U << MINT_SIGHUP);
}

static bool expect_marker(AesApp *app, uint32_t marker)
{
    for (int i = 0; i < 100; ++i) {
        VTermScreenCell cell;
        VERIFY(aes_app_step(app, 20) >= 0);
        if (terminal_cell(app->sessions->terminal, (VTermPos){0, 0}, &cell) && cell.chars[0] == marker)
            return true;
    }
    VERIFY(false);
}

static bool probe_emucon_command(void)
{
    struct ptos_termios term;
    char input[8];

    VERIFY(Fcntl(0, (long)(uintptr_t)&term, PTOS_TCGETS) == 0 &&
           (term.iflag & PTOS_PTY_ICRNL) &&
           (term.lflag & (PTOS_PTY_ICANON | PTOS_PTY_ISIG)) == (PTOS_PTY_ICANON | PTOS_PTY_ISIG));
    VERIFY(Psignal(MINT_SIGINT, catch_terminal_signal) >= 0);
    VERIFY(Fwrite(1, 6, "READY]") == 6);
    VERIFY(Fread(0, sizeof(input), input) == 2 && !memcmp(input, "q\n", 2));
    VERIFY(Fwrite(1, 6, "ENTER}") == 6);
    long read_result = Fread(0, sizeof(input), input);
    VERIFY(read_result == EINTR && (terminal_signals & (1U << MINT_SIGINT)));
    VERIFY(Fwrite(1, 9, "\nSIGINT!\n") == 9);
    return true;
}

static bool probe_emucon_arrows(void)
{
    static const char *const expected[] = {"\x1b[A", "\x1b" "C"};
    static const char ready[] = "]}";
    struct ptos_termios saved;

    VERIFY(Fcntl(0, (long)(uintptr_t)&saved, PTOS_TCGETS) == 0);
    VERIFY(set_raw(0));
    for (size_t i = 0; i < sizeof(expected) / sizeof(*expected); ++i) {
        char input[3];
        size_t length = strlen(expected[i]), received = 0;

        VERIFY(Fwrite(1, 1, ready + i) == 1);
        while (received < length) {
            long count = Fread(0, length - received, input + received);
            VERIFY(count > 0);
            received += (size_t)count;
        }
        VERIFY(!memcmp(input, expected[i], length));
    }
    VERIFY(Fcntl(0, (long)(uintptr_t)&saved, PTOS_TCSETS) == 0);
    return Fwrite(1, 9, "ARROWS&\r\n") == 9;
}

static bool probe_emucon_quit(void)
{
    char input;

    VERIFY(Fwrite(1, 5, "QUIT]") == 5);
    (void)Fread(0, 1, &input);
    (void)Fwrite(1, 1, "~");
    return false;
}

static bool check_terminal_signals(AesApp *app)
{
    AesSession *session = app->sessions;
    const char *args[] = {launch_probe_path, "signals", NULL};
    const char *env[] = {NULL};

    session->pty = native_pty_open(app->loop, session->terminal, session->view.rows, session->view.cols);
    VERIFY(session->pty);
    gemdos_fd_t slave = Fopen(native_pty_slave_path(session->pty), O_RDWR);
    VERIFY(slave >= 0);
    PEXECVE_LAUNCH launch = {
        .path = (uintptr_t)launch_probe_path, .argv = (uintptr_t)args, .envp = (uintptr_t)env,
        .flags = PEXECVE_STDIO | PEXECVE_CTTY, .process_fd = -1, .stdio_fd = slave,
    };
    long child = PexecveStart(&launch);
    VERIFY(Fclose(slave) == 0 && child > 0);
    VERIFY(expect_marker(app, 'R'));
    native_pty_key(session->pty, 3);
    native_pty_key(session->pty, 26);
    VERIFY(native_pty_resize(session->pty, session->view.rows + 1, session->view.cols));
    VERIFY(expect_marker(app, 'S'));
    native_pty_close(session->pty);
    session->pty = NULL;
    VERIFY(Pwaitpid(child, 0, NULL) == (child << 16));
    puts("PTY Ctrl-C, Ctrl-Z, resize and hangup probe passed");
    return true;
}
#endif

static bool expect_window(AesApp *app, const GRECT *expected)
{
    AesSession *session = app->sessions;
    for (int i = 0; i < 16; ++i) {
        GRECT current;

        VERIFY(aes_app_step(app, 0) >= 0);
        VERIFY(mt_wind_get_grect(session->window, WF_CURRXYWH, &current, &app->aes));
        if (current.g_x == expected->g_x && current.g_y == expected->g_y &&
            current.g_w == expected->g_w && current.g_h == expected->g_h)
            return true;
    }
    fprintf(stderr, "pt/Term AES+MU_IO probe failed: expected window geometry\n");
    return false;
}

static bool check_physical_bios_console(void)
{
    static const char marker[] = "\r\npt/Term physical BIOS tab\tOK\r\n";
    gemdos_fd_t saved = Fdup(-1);
    gemdos_fd_t physical = Fopen("V:/dev/con", O_RDWR);

    VERIFY(saved >= 0 && physical >= 0 && Fforce(-1, physical) == 0 && Fclose(physical) == 0);
    for (size_t i = 0; i < sizeof(marker) - 1; ++i)
        VERIFY(Bconout(2, marker[i]) == 1);
    physical = Fopen("V:/dev/con", O_RDONLY);
    VERIFY(physical >= 0 && Fforce(-1, physical) == 0 && Fclose(physical) == 0);
    VERIFY(Bcostat(2) == 0 && Bconout(2, 'x') == EACCDN);
    physical = Fopen("V:/dev/con", O_WRONLY);
    VERIFY(physical >= 0 && Fforce(-1, physical) == 0 && Fclose(physical) == 0);
    VERIFY(Bconstat(2) == 0 && Bconin(2) == EACCDN);
    VERIFY(Fforce(-1, saved) == 0 && Fclose(saved) == 0);
    return true;
}

static bool check_app(AesApp *app)
{
    AesSession *session = app->sessions;
    GRECT bounds, full;
    short kind;
    short toggle[8] = {WM_FULLED, app->id, 0, session->window};

    VERIFY(mt_wind_get_int(session->window, WF_KIND, &kind, &app->aes) && (kind & FULLER));
    VERIFY(mt_wind_get_grect(session->window, WF_CURRXYWH, &bounds, &app->aes));
    VERIFY(mt_wind_get_grect(session->window, WF_FULLXYWH, &full, &app->aes));

    bounds.g_w -= 8;
    VERIFY(send_words(&app->aes, app->id, (short[8]){WM_SIZED, app->id, 0, session->window,
                                     bounds.g_x, bounds.g_y, bounds.g_w, bounds.g_h}));
    VERIFY(expect_window(app, &bounds));
    VERIFY(send_words(&app->aes, app->id, toggle) && expect_window(app, &full));
    VERIFY(send_words(&app->aes, app->id, toggle) && expect_window(app, &bounds));

    VERIFY(check_native_pty(app));
#ifdef PTOS_JOB_GETSID
    VERIFY(check_terminal_signals(app));
#endif
    VERIFY(app->show_about);

    VERIFY(send_words(&app->aes, app->id, (short[8]){WM_CLOSED, app->id, 0, session->window}));
    for (int i = 0; i < 16 && app->running; ++i)
        VERIFY(aes_app_step(app, 0) >= 0);
    VERIFY(!app->running);
    return true;
}

static bool expect_packaged_reply(AESGLOBAL *aes, gemdos_fd_t slave, const char *expected)
{
    char bytes[64];
    size_t length = strlen(expected), received = 0;
    PTOS_POLLFD fd = {.fd = slave, .events = PTOS_POLLIN};
    struct EVNT_MULTI_OPTS options = {.milliseconds = 4000, .fds = &fd, .fd_count = 1};
    struct EVNT_MULTI_OUTPUT output;

    VERIFY(length <= sizeof(bytes));
    while (received < length) {
        int32_t events = mt_evnt_multi(MU_IO | MU_TIMER, &options, &output, aes);
        VERIFY(events >= 0 && (events & MU_IO) && (fd.revents & PTOS_POLLIN));
        long count = Fread(slave, length - received, bytes + received);
        VERIFY(count > 0);
        received += (size_t)count;
    }
    if (memcmp(bytes, expected, length)) {
        fputs("Unexpected packaged pt/Term reply:", stderr);
        for (size_t i = 0; i < length; ++i)
            fprintf(stderr, " %02x", (unsigned)(unsigned char)bytes[i]);
        fputc('\n', stderr);
        return false;
    }
    return true;
}

static bool check_packaged_pty(AESGLOBAL *aes)
{
    static const char query[] = "\x1b[6n\x1b[?u\x1b[>1u\x1b[?u";
    static const char pop[] = "\x1b[<u\x1b[?u";
    char slave_name[16], path[32];

    /* Only the staged app is running with a PTY at this point in the guest. */
    long directory = Dopendir("V:/dev/pts", 1);
    VERIFY(directory >= 0);
    VERIFY(Dreaddir(sizeof(slave_name), directory, slave_name) == 0);
    snprintf(path, sizeof(path), "V:/dev/pts/%s", slave_name);
    VERIFY(Dreaddir(sizeof(slave_name), directory, slave_name) == ENMFIL);
    VERIFY(Dclosedir(directory) == 0);

    gemdos_fd_t slave = Fopen(path, O_RDWR | O_NONBLOCK);
    VERIFY(slave >= 0 && set_raw(slave));
    VERIFY(Fwrite(slave, sizeof(query) - 1, query) == sizeof(query) - 1);
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[1;1R\x1b[?0u\x1b[?1u"));

    puts("CSI u mode ready for QEMU keyboard input");
    fflush(stdout);
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[27u\x1b[105;5u\t\x1b[97;3u"
                                            "\x1b[1;2A\x1b[13~\x1b[14;2~\x1b[3~\x7f" "a"));
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[9;5u\x1b[13;2u\x1b[127;5u\r"));
#if defined(__x86_64__)
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[23~\x1b[24~"));
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[14;2~\x1b[15;2~\x1b[23;2~\x1b[24;2~"));
    puts("x32 Shift+F4/F5 and Shift+F11/F12 probe passed");
#endif

    VERIFY(Fwrite(slave, sizeof(pop) - 1, pop) == sizeof(pop) - 1);
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[?0u"));
    puts("Legacy mode ready for QEMU keyboard input");
    fflush(stdout);
    VERIFY(expect_packaged_reply(aes, slave, "\t\x1b"));
#if defined(__x86_64__)
    VERIFY(expect_packaged_reply(aes, slave, "\x1b[23~\x1b[24~\x1b[23;2~\x1b[24;2~"));
#endif
    puts("CSI u QEMU keyboard probe passed");
    VERIFY(Fclose(slave) == 0);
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
    VERIFY(window > 0 && check_packaged_pty(&aes));
    VERIFY(send_words(&aes, peer, (short[8]){WM_CLOSED, aes.ap_id, 0, window}));
    VERIFY(Pwaitpid(pid, 0, NULL) == ((long)pid << 16));
    VERIFY(mt_appl_exit(&aes));
    return true;
}

enum { LAUNCH_PROBE_EXIT = 37 };

#ifdef PTOS_JOB_GETSID
static bool check_stop_before_entry(long child)
{
    VERIFY(child > 0);
    VERIFY(Pkill(child, 0) == 0);
    VERIFY(Pkill(child, MINT_SIGSTOP) == 0);
    VERIFY(Pwaitpid(child, PTOS_WAIT_UNTRACED | PTOS_WAIT_NOHANG, NULL) ==
           ((child << 16) | PTOS_WAIT_STOPPED(MINT_SIGSTOP)));
    VERIFY(Pkill(child, MINT_SIGKILL) == 0);
    VERIFY(Pwaitpid(child, 0, NULL) == ((child << 16) | (MINT_SIGKILL << 8)));
    VERIFY(Pjobcontrol(PTOS_JOB_GETPGID, child, 0) == ESRCH);
    VERIFY(Psetpgrp(child, -1) == EFILNF);
    return true;
}

static bool check_queued_job_signals(void)
{
    const char *args[] = {launch_probe_path, "must-not-run", NULL};
    const char *env[] = {NULL};
    PEXECVE_LAUNCH launch = {
        .path = (uintptr_t)launch_probe_path, .argv = (uintptr_t)args,
        .envp = (uintptr_t)env, .process_fd = -1,
    };

    VERIFY(check_stop_before_entry(PexecveStart(&launch)));
    long child = Pfork();
    if (!child)
        _exit(EXIT_FAILURE);
    VERIFY(check_stop_before_entry(child));
    return true;
}

static bool defer_foreground_successor(short leader)
{
    const char *args[] = {launch_probe_path, "deferred-group", NULL};
    const char *env[] = {NULL};
    PEXECVE_LAUNCH launch = {
        .path = (uintptr_t)launch_probe_path, .argv = (uintptr_t)args,
        .envp = (uintptr_t)env, .process_fd = -1,
    };
    short self = Pgetpid();
    int32_t group = self;

    VERIFY(Psignal(MINT_SIGTTOU, MINT_SIG_IGN) >= 0);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, 0) == self);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCSPGRP) == 0);
    VERIFY(PexecveDefer(&launch) == 0);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, leader) == leader);
    VERIFY(Pkill(-self, 0) == EFILNF);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == 0);
    VERIFY(Pjobcontrol(PTOS_JOB_SETSID, 0, 0) == EPERM);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, 0) == self);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == self);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, leader) == leader);
    return true;
}

static bool check_signal_pause_mask(void)
{
    unsigned long mask = (1UL << MINT_SIGTSTP) | (1UL << MINT_SIGUSR1);
    short self = Pgetpid();

    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, 0) == self);
    VERIFY(Psignal(MINT_SIGUSR1, catch_terminal_signal) >= 0);
    VERIFY(Psigblock(mask) >= 0 && Pkill(self, MINT_SIGTSTP) == 0);
    Psigpause(0);
    VERIFY(terminal_signals & (1UL << MINT_SIGUSR1));
    VERIFY(Psigsetmask(0) == (long)mask);
    return true;
}

static bool check_job_control(short leader)
{
    int32_t group;
    struct ptos_termios term;
    char input;
    short foreign_group = Pjobcontrol(PTOS_JOB_GETPGID, Pgetppid(), 0);
    VERIFY(foreign_group > 0 && foreign_group != leader);
    group = foreign_group;
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCSPGRP) == EPERM);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == leader);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, 0) == EPERM);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, Pgetppid(), 0) == ESRCH);
    VERIFY(Psetpgrp(0, 0) == leader);
    VERIFY(Pseteuid(480) == 480);
    VERIFY(Psetpgrp(Pgetppid(), -2) == foreign_group);
    VERIFY(Pseteuid(0) == 0);
    long paused = Pfork();
    VERIFY(paused >= 0);
    if (!paused)
        _exit(check_signal_pause_mask() ? LAUNCH_PROBE_EXIT : EXIT_FAILURE);
    VERIFY(Pwaitpid(paused, PTOS_WAIT_UNTRACED, NULL) ==
           ((paused << 16) | PTOS_WAIT_STOPPED(MINT_SIGTSTP)));
    VERIFY(Pkill(paused, MINT_SIGCONT) == 0);
    VERIFY(Fpoll_time64(NULL, 0, 50) == 0);
    VERIFY(Pwaitpid(paused, PTOS_WAIT_NOHANG, NULL) == 0);
    VERIFY(Pkill(paused, MINT_SIGUSR1) == 0);
    VERIFY(Pwaitpid(paused, 0, NULL) == ((paused << 16) | LAUNCH_PROBE_EXIT));

    VERIFY(Fcntl(0, (long)(uintptr_t)&term, PTOS_TCGETS) == 0 && !(term.lflag & PTOS_PTY_TOSTOP));
    long child = Pfork();
    VERIFY(child >= 0);
    if (!child) {
        short self = Pgetpid();
        VERIFY(Pjobcontrol(PTOS_JOB_GETSID, 0, 0) == leader);
        VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, 0, foreign_group) == EPERM);
        VERIFY(Psetpgrp(0, 0) == self && Psetpgrp(0, -1) == self);
        terminal_signals = 0;
        VERIFY(Psignal(MINT_SIGTTOU, catch_terminal_signal) >= 0);
        VERIFY(Fcntl(0, PTOS_TCIOFLUSH, PTOS_TCFLSH) == EINTR);
        VERIFY(terminal_signals & (1UL << MINT_SIGTTOU));
        long mask = Psigblock(1UL << MINT_SIGTTOU);
        VERIFY(mask >= 0 && Fcntl(0, PTOS_TCIOFLUSH, PTOS_TCFLSH) == 0);
        VERIFY(Psigsetmask(mask) >= 0 && Psignal(MINT_SIGTTOU, MINT_SIG_IGN) >= 0);
        VERIFY(Fcntl(0, PTOS_TCIOFLUSH, PTOS_TCFLSH) == 0);
        VERIFY(Psignal(MINT_SIGTTOU, MINT_SIG_DFL) >= 0);
        VERIFY(Psignal(MINT_SIGALRM, catch_terminal_signal) >= 0 && Tmalarm(100) == 0);
        VERIFY(Fread(0, 1, &input) == EINTR);
        VERIFY(terminal_signals & (1U << MINT_SIGALRM));
        VERIFY(Fwrite(1, 1, "x") == EINTR);
        _exit(LAUNCH_PROBE_EXIT);
    }

    VERIFY(Pjobcontrol(PTOS_JOB_SETSID, 0, 0) == EPERM);
    VERIFY(Pjobcontrol(PTOS_JOB_SETPGID, child, 0) == child);
    VERIFY(Psetpgrp(child, -1) == child && Pjobcontrol(PTOS_JOB_GETPGID, child, 0) == child);
    long stopped = (child << 16) | PTOS_WAIT_STOPPED(MINT_SIGTTIN);
    VERIFY(Pwaitpid(-child, PTOS_WAIT_UNTRACED, NULL) == stopped);
    VERIFY(Fpoll_time64(NULL, 0, 180) == 0);
    VERIFY(Pwaitpid(-child, PTOS_WAIT_UNTRACED | PTOS_WAIT_NOHANG, NULL) == 0);
    VERIFY(Fcntl(0, (long)(uintptr_t)&term, PTOS_TCGETS) == 0);
    term.lflag |= PTOS_PTY_TOSTOP;
    VERIFY(Fcntl(0, (long)(uintptr_t)&term, PTOS_TCSETS) == 0);
    VERIFY(Pkill(-child, MINT_SIGCONT) == 0);
    VERIFY(Pwaitpid(-child, PTOS_WAIT_UNTRACED, NULL) ==
           ((child << 16) | PTOS_WAIT_STOPPED(MINT_SIGTTOU)));
    group = child;
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCSPGRP) == 0);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == child);
    VERIFY(Pkill(-child, MINT_SIGCONT) == 0);
    VERIFY(Pwaitpid(-child, 0, NULL) == ((child << 16) | LAUNCH_PROBE_EXIT));

    /* A classic caller can reuse the number of the former foreground group. */
    long next = Pfork();
    VERIFY(next >= 0);
    if (!next)
        _exit(Fpoll_time64(NULL, 0, 500) == 0 ? LAUNCH_PROBE_EXIT : EXIT_FAILURE);
    VERIFY(Psetpgrp(next, child) == child);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == 0);
    VERIFY(Pwaitpid(-child, 0, NULL) == ((next << 16) | LAUNCH_PROBE_EXIT));

    long owner = Pfork();
    VERIFY(owner >= 0);
    if (!owner)
        _exit(defer_foreground_successor(leader) ? LAUNCH_PROBE_EXIT : EXIT_FAILURE);
    VERIFY(Pwaitpid(owner, 0, NULL) == ((owner << 16) | LAUNCH_PROBE_EXIT));
    VERIFY(Pkill(-owner, 0) == 0);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == owner);
    VERIFY(Pkill(-owner, MINT_SIGKILL) == 0);
    return true;
}
#endif

static bool check_cursor_reply(int input, int output, int error, char column)
{
    char position[] = "\x1b[1;1H";
    static const char query[] = "\x1b[6n";
    char reply[] = "\x1b[1;1R";
    char bytes[sizeof(reply) - 1];
    POLLFD fd = {.fd = input, .events = POLLIN};

    position[4] = reply[4] = column;
    VERIFY(write(error, position, sizeof(position) - 1) == sizeof(position) - 1);
    VERIFY(write(output, query, sizeof(query) - 1) == sizeof(query) - 1);
    VERIFY(Fpoll_time64(&fd, 1, 2000) == 1 && (fd.revents & POLLIN));
    VERIFY(read(input, bytes, sizeof(bytes)) == sizeof(bytes) && !memcmp(bytes, reply, sizeof(bytes)));
    return true;
}

static bool check_launch_stdio(int argc, char **argv)
{
    char directory[260];
    const char *tag = getenv("PTTERM_PROBE");

    VERIFY(argc == 3);
    if (!strcmp(argv[0], "argv zero"))
        VERIFY(!strcmp(argv[1], "two \"words\"") && !*argv[2]);
    else
        VERIFY(!strcmp(argv[0], launch_probe_path) && !strcmp(argv[1], "two words"));
    VERIFY(tag && !strcmp(tag, "env") && Dgetpath(directory, 3) == 0 && !strcmp(directory, "\\AUTO"));
#ifdef PTOS_JOB_GETSID
    short self = Pgetpid();
    int32_t group, session;
    VERIFY(Pjobcontrol(PTOS_JOB_GETSID, 0, 0) == self && Pgetpgrp() == self);
    VERIFY(Fcntl(0, (long)(uintptr_t)&group, PTOS_TIOCGPGRP) == 0 && group == self);
    VERIFY(Fcntl(0, (long)(uintptr_t)&session, PTOS_TIOCGSID) == 0 && session == self);
    if (!strcmp(argv[2], "job"))
        return check_job_control(self);
#endif
    VERIFY(set_raw(0));
    if (!*argv[2])
        return check_cursor_reply(0, 1, 2, '1');

    /* Keep both sessions live until the test releases them individually. */
    VERIFY(!strcmp(argv[2], "3") || !strcmp(argv[2], "5"));
    char gate[] = "C:\\AUTO\\GATE0";
    gate[sizeof(gate) - 2] = *argv[2];
    VERIFY(check_cursor_reply(0, 1, 2, *argv[2]));
    for (int i = 0; i < 250; ++i) {
        gemdos_fd_t fd = Fopen(gate, O_RDONLY);
        if (fd >= 0) {
            VERIFY(Fclose(fd) == 0);
            return check_cursor_reply(0, 1, 2, *argv[2]);
        }
        VERIFY(Fpoll_time64(NULL, 0, 20) == 0);
    }
    VERIFY(false);
}

static bool check_launch_messages(short pid, AESGLOBAL *aes)
{
    struct EVNT_MULTI_OPTS pause = {.milliseconds = 2000};
    struct EVNT_MULTI_OUTPUT output;
    bool queued = false, exited = false;

    for (int i = 0; i < 16 && !(queued && exited); ++i) {
        uint8_t bytes[16];
        VERIFY(mt_evnt_multi(MU_MESAG | MU_TIMER, &pause, &output, aes) == MU_MESAG);
        struct AES_MESSAGE_INFO *message = &output.message;
        VERIFY(message->size <= sizeof(bytes) && mt_appl_read(bytes, sizeof(bytes), aes) == (int)message->size);
        if (message->name == EMPTY_NAME && !message->size)
            queued = true;
        /* Native CH_EXIT supplies the last six AES words in network order. */
        if (message->name == CH_EXIT && message->size == 12) {
            VERIFY((bytes[2] << 8 | bytes[3]) == pid && (bytes[4] << 8 | bytes[5]) == LAUNCH_PROBE_EXIT);
            exited = true;
        }
    }
    VERIFY(queued && exited);
    return true;
}

static short wait_for_top_window(AESGLOBAL *aes, short peer, short other)
{
    for (int i = 0; i < 100; ++i) {
        short window, owner;
        if (mt_wind_get(0, WF_TOP, &window, &owner, NULL, NULL, aes) &&
            owner == peer && window > 0 && window != other)
            return window;
        mt_evnt_timer(20, aes);
    }
    return -1;
}

static bool request_pty(AESGLOBAL *launcher, short peer, bool tagged, char *path, size_t capacity)
{
    uint8_t launch[PTOS_TOSRUN_PREFIX_BYTES + sizeof(launch_probe_path)];
    struct EVNT_MULTI_OPTS pause = {.milliseconds = 2000};
    struct EVNT_MULTI_OUTPUT output;
    size_t prefix = tagged ? PTOS_TOSRUN_PREFIX_BYTES : 0;
    int32_t endpoint = 0;
    if (tagged) {
        endpoint = mt_appl_peer_endpoint(launcher->ap_id, launcher);
        VERIFY(endpoint > 0);
        ptos_tosrun_prefix(launch, (uint32_t)endpoint);
    }
    memcpy(launch + prefix, launch_probe_path, sizeof(launch_probe_path));
    VERIFY(mt_appl_write(peer, PTOS_VA_START, launch, prefix + sizeof(launch_probe_path), launcher) == 0);

    for (int i = 0; i < 16; ++i) {
        uint8_t reply[PTOS_TOSRUN_PREFIX_BYTES + sizeof("V:/dev/pts/4294967295")];
        VERIFY(mt_evnt_multi(MU_MESAG | MU_TIMER, &pause, &output, launcher) == MU_MESAG);
        size_t bytes = output.message.size;
        VERIFY(bytes <= sizeof(reply) && mt_appl_read(reply, sizeof(reply), launcher) == (int)bytes);
        if (output.message.name != PTOS_AV_STARTED || output.message.sender != peer)
            continue;
        VERIFY(bytes > prefix && (!tagged || ptos_tosrun_token(reply) == (uint32_t)endpoint));
        const char *slave = (const char *)reply + prefix;
        bytes -= prefix;
        VERIFY(bytes <= capacity && slave[bytes - 1] == 0 && !strncmp(slave, "V:/dev/pts/", 11));
        memcpy(path, slave, bytes);
        return true;
    }
    VERIFY(false);
}

/* Inspect the node without opening it, which would confirm the handoff. */
static int slave_present(const char *path)
{
    const char *name = strrchr(path, '/') + 1;
    char entry[16];
    long directory = Dopendir("V:/dev/pts", 1), result;
    if (directory < 0)
        return -1;
    while ((result = Dreaddir(sizeof(entry), directory, entry)) == 0 && strcmp(entry, name))
        ;
    if (Dclosedir(directory) != 0 || (result != ENMFIL && result != 0))
        return -1;
    return result == 0;
}

static bool wait_for_slave_removal(const char *path)
{
    for (int i = 0; i < 100; ++i) {
        int present = slave_present(path);
        VERIFY(present >= 0);
        if (!present)
            return true;
        VERIFY(Fpoll_time64(NULL, 0, 20) == 0);
    }
    VERIFY(false);
}

static bool check_offer_teardown(AESGLOBAL *aes, short peer)
{
    AESGLOBAL launcher = {0};
    char offered[sizeof("V:/dev/pts/4294967295")], held[sizeof(offered)];
    short original = wait_for_top_window(aes, peer, 0);
    VERIFY(original > 0 && mt_appl_init(&launcher) > 0);
    VERIFY(request_pty(&launcher, peer, true, offered, sizeof(offered)) && slave_present(offered) == 1);
    VERIFY(mt_appl_exit(&launcher) && wait_for_slave_removal(offered));
    VERIFY(wait_for_top_window(aes, peer, 0) == original);

    VERIFY(mt_appl_init(&launcher) > 0 && request_pty(&launcher, peer, false, offered, sizeof(offered)));
    VERIFY(slave_present(offered) == 1 && mt_appl_exit(&launcher) && wait_for_slave_removal(offered));

    VERIFY(mt_appl_init(&launcher) > 0 && request_pty(&launcher, peer, true, held, sizeof(held)));
    gemdos_fd_t slave = Fopen(held, O_RDWR);
    VERIFY(slave >= 0 && set_raw(slave) && mt_appl_exit(&launcher));

    VERIFY(mt_appl_init(&launcher) > 0 && request_pty(&launcher, peer, true, offered, sizeof(offered)));
    short additional = wait_for_top_window(aes, peer, original);
    VERIFY(additional > 0 && slave_present(offered) == 1);
    VERIFY(mt_appl_exit(&launcher) && wait_for_slave_removal(offered));
    VERIFY(wait_for_top_window(aes, peer, additional) == original);
    VERIFY(check_cursor_reply(slave, slave, slave, '4') && Fclose(slave) == 0);
    VERIFY(wait_for_slave_removal(held));
    puts("TOSRUN endpoint teardown probe passed");
    return true;
}

static bool release_probe(const char *gate, short pid)
{
    gemdos_fd_t fd = Fcreate(gate, 0);
    VERIFY(fd >= 0 && Fclose(fd) == 0);
    VERIFY(Pwaitpid(pid, 0, NULL) == (((long)pid << 16) | LAUNCH_PROBE_EXIT));
    return true;
}

static bool check_overlapping_launches(AESGLOBAL *aes, short peer, SHELW *launch, char **env)
{
    char *args[] = {launch->newcmd, "two words", "3", NULL};
    short first = mt_shel_writeve(SWM_LAUNCHNOW | SW_DEFDIR, TOSAPP, SHW_PARALLEL, launch, args, env, aes);
    short original = wait_for_top_window(aes, peer, 0);
    VERIFY(first > 0 && original > 0);

    args[2] = "5";
    short second = mt_shel_writeve(SWM_LAUNCHNOW | SW_DEFDIR, TOSAPP, SHW_PARALLEL, launch, args, env, aes);
    short additional = wait_for_top_window(aes, peer, original);
    VERIFY(second > 0 && additional > 0);

    VERIFY(release_probe("C:\\AUTO\\GATE5", second));
    VERIFY(send_words(aes, peer, (short[8]){WM_CLOSED, aes->ap_id, 0, additional}));
    VERIFY(wait_for_top_window(aes, peer, additional) == original);
    VERIFY(release_probe("C:\\AUTO\\GATE3", first));
    return true;
}

static bool check_va_start_payload(void)
{
    static const uint8_t path[] = "C:\\MY TOOLS\\DEMO.TTP";
    static const uint8_t counted[] = "C:\\MY TOOLS\\DEMO.TTP\0\000\020\000\003"
        "\017\"two words\"  ''" "C:\\MY TOOLS\\DEMO.TTP\0two words\0\0";
    static const uint8_t long_tail[] = "C:\\MY TOOLS\\DEMO.TTP\0\000\021\000\003"
        "\177\"two words\"  ''\0" "C:\\MY TOOLS\\DEMO.TTP\0two words\0\0";
    static const uint8_t empty[] = "C:\\MY TOOLS\\DEMO.TTP\0\000\001\000\001\000"
        "C:\\MY TOOLS\\DEMO.TTP";
    static const uint8_t vector[] = "C:\\MY TOOLS\\DEMO.TTP\0\000\000\000\003"
        "argv zero\0two \"words\"\0";
    uint8_t exchange[PTOS_TOSRUN_PREFIX_BYTES + sizeof(vector)];
    const uint8_t *body = exchange;
    size_t bytes = sizeof(exchange);
    uint32_t token;

    ptos_tosrun_prefix(exchange, 0x12345678);
    memcpy(exchange + PTOS_TOSRUN_PREFIX_BYTES, vector, sizeof(vector));
    VERIFY(ptterm_va_start_unwrap(&body, &bytes, &token) && token == 0x12345678);
    VERIFY(bytes == sizeof(vector) && ptterm_va_start_program(PTOS_VA_STARTVE, body, bytes) == (const char *)body);
    body = exchange;
    bytes = PTOS_TOSRUN_PREFIX_BYTES;
    VERIFY(ptterm_va_start_unwrap(&body, &bytes, &token) && !bytes && token == 0x12345678);
    body = exchange;
    bytes = PTOS_TOSRUN_PREFIX_BYTES - 1;
    VERIFY(!ptterm_va_start_unwrap(&body, &bytes, &token));
    VERIFY(ptterm_va_start_program(PTOS_VA_START, path, sizeof(path)) == (const char *)path);
    VERIFY(ptterm_va_start_program(PTOS_VA_STARTVE, counted, sizeof(counted) - 1) == (const char *)counted);
    VERIFY(ptterm_va_start_program(PTOS_VA_STARTVE, long_tail, sizeof(long_tail) - 1) == (const char *)long_tail);
    VERIFY(ptterm_va_start_program(PTOS_VA_STARTVE, empty, sizeof(empty)) == (const char *)empty);
    VERIFY(ptterm_va_start_program(PTOS_VA_STARTVE, vector, sizeof(vector)) == (const char *)vector);
    VERIFY(!ptterm_va_start_program(PTOS_VA_START, counted, sizeof(counted) - 1));
    VERIFY(!ptterm_va_start_program(PTOS_VA_STARTVE, counted, sizeof(counted)));
    VERIFY(!ptterm_va_start_program(PTOS_VA_STARTVE, counted, sizeof(counted) - 2));
    return true;
}

#ifdef PTOS_JOB_GETSID
static bool emucon_cursor(AesLoop *loop, Terminal *terminal, int row, uint32_t previous)
{
    struct EVNT_MULTI_OPTS pause = {.milliseconds = 25};

    for (int attempt = 0; attempt < 120; ++attempt) {
        VTermScreenCell cell;
        VERIFY(aes_loop_step(loop, MU_TIMER, &pause, NULL, NULL) >= 0);
        VTermPos position = terminal_cursor(terminal);
        if ((row < 0 || position.row == row) && position.col > 0) {
            --position.col;
            if (terminal_cell(terminal, position, &cell) && cell.chars[0] == previous)
                return true;
        }
    }
    VERIFY(false);
}

static bool emucon_has_glyph(Terminal *terminal, int rows, int cols, uint32_t glyph)
{
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < cols; ++col) {
            VTermScreenCell cell;
            if (terminal_cell(terminal, (VTermPos){row, col}, &cell) && cell.chars[0] == glyph)
                return true;
        }
    return false;
}

static void emucon_type(NativePty *pty, const char *text)
{
    while (*text)
        native_pty_key(pty, *text++);
}

static bool check_emucon_resize(AESGLOBAL *aes, const char *program)
{
    enum { ROWS = 12, INITIAL_COLS = 24, NARROW_COLS = 16 };
    const char *args[] = {program, NULL};
    const char *env[] = {"TERM=vt52", NULL};
    const char directory[] = "C:\\PTTERM";
    const char line[] = "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzp";
    const char glyph_file[] = "C:\\PTTERM\\GLYPH.TXT";
    struct EVNT_MULTI_OPTS pause = {.milliseconds = 25};

    AesLoop *loop = aes_loop_create(aes);
    Terminal *terminal = terminal_create(ROWS, INITIAL_COLS, NULL, NULL);
    VERIFY(loop && terminal);
    NativePty *pty = native_pty_open(loop, terminal, ROWS, INITIAL_COLS);
    VERIFY(pty && native_pty_set_emucon(pty));

    gemdos_fd_t slave = Fopen(native_pty_slave_path(pty), O_RDWR);
    VERIFY(slave >= 0);
    PEXECVE_LAUNCH launch = {
        .path = (uintptr_t)program, .argv = (uintptr_t)args, .envp = (uintptr_t)env,
        .directory = (uintptr_t)directory, .flags = PEXECVE_STDIO | PEXECVE_CTTY,
        .process_fd = -1, .stdio_fd = slave,
    };
    long pid = PexecveStart(&launch);
    VERIFY(Fclose(slave) == 0 && pid > 0);
    VERIFY(emucon_cursor(loop, terminal, -1, '>'));

    VTermPos prompt = terminal_cursor(terminal);
    native_pty_arrow(pty, VTERM_KEY_UP);
    native_pty_key(pty, 'x');
    native_pty_key(pty, 0x7f);  /* The routed terminal reserves DEL for Delete. */
    native_pty_key(pty, 'y');
    VERIFY(emucon_cursor(loop, terminal, prompt.row, 'y') &&
           terminal_cursor(terminal).col == prompt.col + 2);
    native_pty_key(pty, 3);
    VERIFY(emucon_cursor(loop, terminal, -1, '>'));

    int row = terminal_cursor(terminal).row;
    emucon_type(pty, line);
    native_pty_key(pty, 0x82);  /* GEM Atari key for U+00E9, sent as UTF-8. */
    VERIFY(emucon_cursor(loop, terminal, row, 0xe9));
    emucon_type(pty, "qx");
    VERIFY(emucon_cursor(loop, terminal, row, 'x'));

    VERIFY(terminal_resize(terminal, ROWS, NARROW_COLS));
    VERIFY(native_pty_resize(pty, ROWS, NARROW_COLS));
    native_pty_key(pty, '\b');
    VERIFY(emucon_cursor(loop, terminal, row, 'q'));
    VTermPos position = terminal_cursor(terminal);
    VTermScreenCell cell;
    VERIFY(position.col >= 2 &&
           terminal_cell(terminal, (VTermPos){row, position.col - 2}, &cell) &&
           cell.chars[0] == 0xe9);
    puts("EmuCON UTF-8 keyboard input and redraw probe passed");
    native_pty_key(pty, 3);
    VERIFY(emucon_cursor(loop, terminal, -1, '>'));

    long fixture = Fcreate(glyph_file, 0);
    VERIFY(fixture >= 0 && Fwrite(fixture, 3, "\x81\r\n") == 3 && Fclose(fixture) == 0);
    emucon_type(pty, "type glyph.txt\r");
    for (int attempt = 0; attempt < 120 && !emucon_has_glyph(terminal, ROWS, NARROW_COLS, 0xfc); ++attempt)
        VERIFY(aes_loop_step(loop, MU_TIMER, &pause, NULL, NULL) >= 0);
    VERIFY(emucon_has_glyph(terminal, ROWS, NARROW_COLS, 0xfc) && Fdelete(glyph_file) == 0);
    puts("EmuCON Atari ST text probe passed");

    emucon_type(pty, "probe emucon-cooked\r");
    VERIFY(emucon_cursor(loop, terminal, -1, ']'));
    emucon_type(pty, "x\bq\r");
    VERIFY(emucon_cursor(loop, terminal, -1, '}'));
    native_pty_key(pty, 3);
    VERIFY(emucon_cursor(loop, terminal, -1, '>'));
    VERIFY(emucon_has_glyph(terminal, ROWS, NARROW_COLS, '!'));
    puts("EmuCON external command terminal modes probe passed");

    emucon_type(pty, "probe emucon-arrows\r");
    VERIFY(emucon_cursor(loop, terminal, -1, ']'));
    terminal_set_mode(terminal, TERMINAL_MODE_ANSI);
    native_pty_arrow(pty, VTERM_KEY_UP);
    VERIFY(emucon_cursor(loop, terminal, -1, '}'));
    terminal_set_mode(terminal, TERMINAL_MODE_ATARI_VT52);
    native_pty_arrow(pty, VTERM_KEY_RIGHT);
    VERIFY(emucon_cursor(loop, terminal, -1, '>') &&
           emucon_has_glyph(terminal, ROWS, NARROW_COLS, '&'));
    terminal_set_mode(terminal, TERMINAL_MODE_AUTO);
    puts("EmuCON raw foreground arrow keys probe passed");

    emucon_type(pty, "probe emucon-quit\r");
    VERIFY(emucon_cursor(loop, terminal, -1, ']'));
    native_pty_key(pty, 28);  /* Ctrl-\ is the default cooked VQUIT. */
    VERIFY(emucon_cursor(loop, terminal, -1, '>') &&
           !emucon_has_glyph(terminal, ROWS, NARROW_COLS, '~'));
    puts("EmuCON SIGQUIT foreground command probe passed");

    emucon_type(pty, "exit\r");
    for (int attempt = 0; attempt < 120 && native_pty_active(pty); ++attempt)
        VERIFY(aes_loop_step(loop, MU_TIMER, &pause, NULL, NULL) >= 0);
    VERIFY(!native_pty_active(pty) && Pwaitpid(pid, 0, NULL) == (pid << 16));
    native_pty_close(pty);
    terminal_destroy(terminal);
    aes_loop_destroy(loop);
    puts("EmuCON resize and near-edge editing probe passed");
    return true;
}

static bool expect_emucon_exit(long pid)
{
    long status = 0;

    for (int i = 0; i < 80 && !status; ++i) {
        status = Pwaitpid(pid, PTOS_WAIT_NOHANG, NULL);
        if (!status)
            VERIFY(Fpoll_time64(NULL, 0, 25) == 0);
    }
    if (!status) {
        Pkill(pid, MINT_SIGKILL);
        Pwaitpid(pid, 0, NULL);
    }
    VERIFY(status == (pid << 16));
    return true;
}

static bool check_emucon_redirected_eof(const char *program)
{
    const char fixture[] = "C:\\PTTERM\\EOF.TXT";
    const char *args[] = {program, NULL};
    const char *env[] = {NULL};
    gemdos_fd_t ends[2], saved = Fdup(-1);
    gemdos_fd_t file = Fcreate(fixture, 0);

    VERIFY(saved >= 0 && file >= 0 && Fclose(file) == 0);
    file = Fopen(fixture, O_RDONLY);
    VERIFY(file >= 0 && Fpipe(ends) == 0 && Fclose(ends[1]) == 0);
    const gemdos_fd_t sources[] = {file, ends[0]};
    PEXECVE_LAUNCH launch = {
        .path = (uintptr_t)program, .argv = (uintptr_t)args, .envp = (uintptr_t)env,
        .directory = (uintptr_t)"C:\\PTTERM", .process_fd = -1,
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        VERIFY(Fforce(-1, sources[i]) == 0);
        long pid = PexecveStart(&launch);
        VERIFY(Fforce(-1, saved) == 0 && Fclose(sources[i]) == 0 && pid > 0);
        VERIFY(expect_emucon_exit(pid));
    }
    VERIFY(Fclose(saved) == 0 && Fdelete(fixture) == 0);
    puts("EmuCON file and pipe EOF probe passed");
    return true;
}

static bool check_emucon_hangup(AESGLOBAL *aes, const char *program)
{
    enum { ROWS = 12, COLS = 24 };
    const char *args[] = {program, NULL};
    const char *env[] = {"TERM=vt52", NULL};

    AesLoop *loop = aes_loop_create(aes);
    Terminal *terminal = terminal_create(ROWS, COLS, NULL, NULL);
    VERIFY(loop && terminal);
    NativePty *pty = native_pty_open(loop, terminal, ROWS, COLS);
    VERIFY(pty);
    terminal_set_mode(terminal, TERMINAL_MODE_ATARI_VT52);
    gemdos_fd_t slave = Fopen(native_pty_slave_path(pty), O_RDWR);
    gemdos_fd_t physical = Fdup(-1);
    VERIFY(slave >= 0 && physical >= 0 && Fforce(-1, slave) == 0);

    /* Inherit the BIOS binding without a controlling session or SIGHUP. */
    PEXECVE_LAUNCH launch = {
        .path = (uintptr_t)program, .argv = (uintptr_t)args, .envp = (uintptr_t)env,
        .directory = (uintptr_t)"C:\\PTTERM", .process_fd = -1,
    };
    long pid = PexecveStart(&launch);
    VERIFY(Fforce(-1, physical) == 0 && Fclose(physical) == 0 && Fclose(slave) == 0 && pid > 0);
    VERIFY(emucon_cursor(loop, terminal, -1, '>'));
    VTermPos prompt = terminal_cursor(terminal);

    VERIFY(Pkill(pid, MINT_SIGINT) == 0 && Fpoll_time64(NULL, 0, 50) == 0);
    native_pty_key(pty, 'x');
    VERIFY(emucon_cursor(loop, terminal, prompt.row, 'x') &&
           terminal_cursor(terminal).col == prompt.col + 1);
    /* A generic PTY uses DEL as its configured erase byte. */
    native_pty_key(pty, 0x7f);
    VERIFY(emucon_cursor(loop, terminal, prompt.row, '>') &&
           terminal_cursor(terminal).col == prompt.col);
    puts("EmuCON PTY erase character probe passed");

    native_pty_close(pty);
    VERIFY(expect_emucon_exit(pid));
    terminal_destroy(terminal);
    aes_loop_destroy(loop);
    puts("EmuCON interrupted read and BIOS hangup probe passed");
    return true;
}

#endif

static bool check_emucon(AESGLOBAL *aes)
{
    char program[] = "C:\\PTTERM\\EMUCON.TOS";
    char destination[] = "C:\\PTTERM\\BIOSQEMU";
    char *args[] = {program, NULL};
    char *env[] = {"TERM=vt52", NULL};
    SHELW launch = {.newcmd = program, .defdir = "C:\\PTTERM"};

    long binary = Fopen(program, 0);
    if (binary == EFILNF)
        return true;
    VERIFY(binary >= 0 && Fclose(binary) == 0);
#ifdef PTOS_JOB_GETSID
    VERIFY(check_emucon_resize(aes, program));
    VERIFY(check_emucon_hangup(aes, program));
    VERIFY(check_emucon_redirected_eof(program));
#endif
    VERIFY(mt_shel_find(program, aes));
    short pid = mt_shel_writeve(SWM_LAUNCHNOW | SW_DEFDIR, TOSAPP, SHW_PARALLEL,
                                &launch, args, env, aes);
    VERIFY(pid > 0);
    short peer = mt_appl_find("PTTERM", aes);
    short window, owner;
    VERIFY(peer > 0 && mt_wind_get(0, WF_TOP, &window, &owner, NULL, NULL, aes) &&
           window > 0 && owner == peer);

    puts("EmuCON ready for QEMU keyboard input");
    fflush(stdout);
    long directory = -1;
    for (int attempt = 0; attempt < 300 && directory < 0; ++attempt) {
        directory = Dopendir(destination, 1);
        if (directory < 0)
            mt_evnt_timer(50, aes);
    }
    VERIFY(directory >= 0 && Dclosedir(directory) == 0);
    puts("EmuCON accepted QEMU keyboard input");
    fflush(stdout);
    VERIFY(Pwaitpid(pid, 0, NULL) == ((long)pid << 16));
    VERIFY(Ddelete(destination) == 0);
    puts("EmuCON interactive probe passed");
    return true;
}

static bool check_tosrun(void)
{
    AESGLOBAL aes = {0};
    char program[] = "C:\\PTTERM\\PROBE.TTP";
    char environment[] = "PTTERM_PROBE=env\0";
    char tail[] = "\017\"two words\"  ''";
    SHELW launch = {.newcmd = program, .defdir = "C:\\AUTO", .env = environment};
    char *args[] = {"argv zero", "two \"words\"", "", NULL};
    char *env[] = {environment, NULL};
    volatile uintptr_t invalid_vector = 1;
    short peer = -1;

    VERIFY(mt_appl_init(&aes) > 0);
    VERIFY(mt_appl_find("PTTERM", &aes) < 0);
    VERIFY(setenv("TOSRUN", "C:\\PTTERM\\PTTERM.PRG", 1) == 0);
    VERIFY(!mt_shel_writeve(SWM_LAUNCHNOW | SW_DEFDIR, TOSAPP, SHW_IMMED,
                            &launch, (char *const *)invalid_vector, env, &aes));
    VERIFY(mt_appl_find("PTTERM", &aes) < 0);
    for (int pass = 0; pass < 2; ++pass) {
        VERIFY(mt_appl_write(aes.ap_id, EMPTY_NAME, NULL, 0, &aes) == 0);
        short pid = pass == 0 ?
            mt_shel_write(SWM_LAUNCHNOW | SW_DEFDIR | SW_ENVIRON, TOSAPP, SHW_IMMED, &launch, tail, &aes) :
            mt_shel_writeve(SWM_LAUNCHNOW | SW_DEFDIR, TOSAPP, SHW_IMMED, &launch, args, env, &aes);
        VERIFY(pid > 0 && Pwaitpid(pid, 0, NULL) == (((long)pid << 16) | LAUNCH_PROBE_EXIT));
        VERIFY(check_launch_messages(pid, &aes));
        short terminal = mt_appl_find("PTTERM", &aes);
        VERIFY(terminal > 0 && (pass == 0 || terminal == peer));
        peer = terminal;

        /* Wait for the UI to drain the PTY and retire its slave node. */
        bool drained = false;
        for (int i = 0; i < 100 && !drained; ++i) {
            long directory = Dopendir("V:/dev/pts", 1);
            char entry[16];
            VERIFY(directory >= 0);
            drained = Dreaddir(sizeof(entry), directory, entry) == ENMFIL;
            VERIFY(Dclosedir(directory) == 0);
            if (!drained)
                mt_evnt_timer(20, &aes);
        }
        VERIFY(drained);
    }
    VERIFY(check_offer_teardown(&aes, peer));
    VERIFY(check_overlapping_launches(&aes, peer, &launch, env));
#ifdef PTOS_JOB_GETSID
    VERIFY(check_queued_job_signals());
    char *job[] = {program, "two words", "job", NULL};
    short job_pid = mt_shel_writeve(SWM_LAUNCHNOW | SW_DEFDIR, TOSAPP, SHW_PARALLEL, &launch, job, env, &aes);
    VERIFY(job_pid > 0);
    long job_status = Pwaitpid(job_pid, 0, NULL);
    if (job_status != (((long)job_pid << 16) | LAUNCH_PROBE_EXIT))
        fprintf(stderr, "Job probe PID %d returned %#lx\n", job_pid, job_status);
    VERIFY(job_status == (((long)job_pid << 16) | LAUNCH_PROBE_EXIT));
    puts("TOSRUN job-control probe passed");
#endif
    VERIFY(check_emucon(&aes));
    short window, owner;
    VERIFY(mt_wind_get(0, WF_TOP, &window, &owner, NULL, NULL, &aes) && window > 0 && owner == peer);
    VERIFY(send_words(&aes, peer, (short[8]){WM_CLOSED, aes.ap_id, 0, window}));
    VERIFY(unsetenv("TOSRUN") == 0);
    VERIFY(mt_appl_exit(&aes));
    return true;
}

int main(int argc, char **argv)
{
#ifdef PTOS_JOB_GETSID
    if (argc == 2 && !strcmp(argv[1], "signals"))
        return probe_terminal_signals() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && !strcmp(argv[1], "emucon-cooked"))
        return probe_emucon_command() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && !strcmp(argv[1], "emucon-arrows"))
        return probe_emucon_arrows() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && !strcmp(argv[1], "emucon-quit"))
        return probe_emucon_quit() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && !strcmp(argv[1], "must-not-run"))
        return EXIT_FAILURE;
    if (argc == 2 && !strcmp(argv[1], "deferred-group"))
        return Fpoll_time64(NULL, 0, 2000) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
#endif
    if (argc > 1)
        return check_launch_stdio(argc, argv) ? LAUNCH_PROBE_EXIT : EXIT_FAILURE;
    if (!check_wait() || !check_va_start_payload() || !check_physical_bios_console())
        return EXIT_FAILURE;

    AesApp app;
    const char *error = aes_app_open(&app);
    if (error)
        fprintf(stderr, "pt/Term AES+MU_IO probe failed: %s\n", error);
    bool ok = !error && check_app(&app);
    aes_app_close(&app);
    if (!ok || !check_packaged_program() || !check_tosrun())
        return EXIT_FAILURE;
    return puts("pt/Term AES+MU_IO probe passed") == EOF ? EXIT_FAILURE : EXIT_SUCCESS;
}
