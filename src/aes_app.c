/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>

#include <gemerror.h>

#include "aes_app.h"
#include "av_start.h"

/* Tree and object indexes in resources/build-rsc.py. */
enum { ABOUT_TREE, MENU_TREE };
enum { WINDOW_KIND = NAME | CLOSER | FULLER | MOVER | SIZER };
enum { ABOUT_OK = 3, DESK_TITLE = 3, FILE_TITLE = 4, DESK_ABOUT = 8, FILE_QUIT = 9,
       TERMINAL_TITLE = 10, ENCODING_TITLE = 11, MODE_AUTO = 14, MODE_VT52 = 16,
       ENCODING_AUTO = 17, ENCODING_ATARI = 19 };

static bool layout_terminal(AesApp *app, AesSession *session)
{
    GRECT work;
    if (!mt_wind_get_grect(session->window, WF_WORKXYWH, &work, &app->aes))
        return false;
    if (!vdi_terminal_layout(&session->view, &work))
        return true;
    return terminal_resize(session->terminal, session->view.rows, session->view.cols) &&
           native_pty_resize(session->pty, session->view.rows, session->view.cols);
}

static void set_window_bounds(AesApp *app, AesSession *session, const GRECT *bounds)
{
    if (mt_wind_set_grect(session->window, WF_CURRXYWH, bounds, &app->aes) &&
        !layout_terminal(app, session))
        session->layout_failed = true;
}

static AesSession *find_session(AesApp *app, short window)
{
    for (AesSession *session = app->sessions; session; session = session->next)
        if (session->window == window)
            return session;
    return NULL;
}

static AesSession *top_session(AesApp *app)
{
    short window, owner;

    if (!mt_wind_get(0, WF_TOP, &window, &owner, NULL, NULL, &app->aes) || owner != app->id)
        return NULL;
    return find_session(app, window);
}

static void update_mode_menu(AesApp *app)
{
    AesSession *session = top_session(app);
    for (short item = MODE_AUTO; item <= MODE_VT52; ++item) {
        mt_menu_ienable(app->menu, item, session != NULL, &app->aes);
        mt_menu_icheck(app->menu, item, session && terminal_mode(session->terminal) ==
                       (TerminalMode)(item - MODE_AUTO), &app->aes);
    }
    for (short item = ENCODING_AUTO; item <= ENCODING_ATARI; ++item) {
        mt_menu_ienable(app->menu, item, session != NULL, &app->aes);
        mt_menu_icheck(app->menu, item, session && terminal_encoding(session->terminal) ==
                       (TerminalEncoding)(item - ENCODING_AUTO), &app->aes);
    }
}

static void select_mode(AesApp *app, short title, short item)
{
    mt_menu_tnormal(app->menu, title, 1, &app->aes);
    AesSession *session = top_session(app);
    if (!session)
        return;

    if (title == TERMINAL_TITLE && item >= MODE_AUTO && item <= MODE_VT52)
        terminal_set_mode(session->terminal, (TerminalMode)(item - MODE_AUTO));
    else if (title == ENCODING_TITLE && item >= ENCODING_AUTO && item <= ENCODING_ATARI &&
             !terminal_set_encoding(session->terminal, (TerminalEncoding)(item - ENCODING_AUTO)))
        session->layout_failed = true;
    update_mode_menu(app);
}

static bool set_title(AesApp *app, AesSession *session, const char *description)
{
    snprintf(session->title, sizeof(session->title), "pt/Term - %s", description);
    return mt_wind_set_ptr(session->window, WF_NAME, session->title, &app->aes);
}

static void destroy_session(AesApp *app, AesSession *session)
{
    if (session->pty)
        native_pty_close(session->pty);
    if (session->window_open)
        mt_wind_close(session->window, &app->aes);
    if (session->window >= 0)
        mt_wind_delete(session->window, &app->aes);
    if (session->terminal)
        terminal_destroy(session->terminal);
    vdi_terminal_close(&session->view);
    free(session);
}

static void close_session(AesApp *app, AesSession *session)
{
    AesSession **link = &app->sessions;

    while (*link != session)
        link = &(*link)->next;
    *link = session->next;
    if (app->current == session)
        app->current = app->sessions;
    destroy_session(app, session);
    update_mode_menu(app);
    if (!app->sessions)
        app->running = false;
}

static AesSession *open_session(AesApp *app)
{
    GRECT desktop, work, previous;

    if (!mt_wind_get_grect(0, WF_WORKXYWH, &desktop, &app->aes))
        return NULL;
    AesSession *session = calloc(1, sizeof(*session));
    if (!session)
        return NULL;
    session->window = -1;

    GRECT bounds = {desktop.g_x + desktop.g_w / 8, desktop.g_y + desktop.g_h / 8,
                    desktop.g_w * 3 / 4, desktop.g_h * 3 / 4};
    if (app->current && mt_wind_get_grect(app->current->window, WF_CURRXYWH, &previous, &app->aes)) {
        enum { WINDOW_OFFSET = 24 };
        if (previous.g_x + WINDOW_OFFSET + bounds.g_w <= desktop.g_x + desktop.g_w)
            bounds.g_x = previous.g_x + WINDOW_OFFSET;
        if (previous.g_y + WINDOW_OFFSET + bounds.g_h <= desktop.g_y + desktop.g_h)
            bounds.g_y = previous.g_y + WINDOW_OFFSET;
    }
    if (!vdi_terminal_open(&session->view, &app->aes))
        goto failed;
    session->window = mt_wind_create_grect(WINDOW_KIND, &desktop, &app->aes);
    if (session->window < 0 || !mt_wind_calc_grect(WC_WORK, WINDOW_KIND, &bounds, &work, &app->aes))
        goto failed;
    vdi_terminal_layout(&session->view, &work);
    session->terminal = terminal_create(session->view.rows, session->view.cols,
                                        &vdi_terminal_callbacks, &session->view);
    if (!session->terminal)
        goto failed;
    session->pty = native_pty_open(app->loop, session->terminal, session->view.rows, session->view.cols);
    if (!session->pty || !set_title(app, session, native_pty_slave_path(session->pty)) ||
        !mt_wind_open_grect(session->window, &bounds, &app->aes))
        goto failed;
    session->window_open = true;
    if (!layout_terminal(app, session))
        goto failed;
    session->next = app->sessions;
    app->sessions = app->current = session;
    update_mode_menu(app);
    return session;

failed:
    destroy_session(app, session);
    return NULL;
}

static bool dial_about(AesApp *app, short mode)
{
    const GRECT *r = &app->about_bounds;

    return mt_form_dial(mode, 0, 0, 0, 0, r->g_x, r->g_y, r->g_w, r->g_h, &app->aes);
}

static void finish_about(AesApp *app)
{
    if (!app->show_about)
        return;

    mt_wind_update(END_MCTRL, &app->aes);
    dial_about(app, FMD_FINISH);
    app->show_about = false;
}

static void open_about(AesApp *app)
{
    GRECT *r = &app->about_bounds;

    if (app->show_about || !mt_form_center_grect(app->about, r, &app->aes) ||
        !dial_about(app, FMD_START))
        return;
    if (!mt_wind_update(BEG_MCTRL | NO_BLOCK, &app->aes)) {
        dial_about(app, FMD_FINISH);
        return;
    }

    /* Let the main event loop continue servicing PTY readiness. */
    app->show_about = true;
    app->about[ABOUT_OK].ob_state &= ~OS_SELECTED;
    if (!mt_objc_draw(app->about, 0, 1, r->g_x, r->g_y, r->g_w, r->g_h, &app->aes))
        finish_about(app);
}

static void about_button(AesApp *app, short x, short y)
{
    const GRECT *r = &app->about_bounds;
    unsigned short state = app->about[ABOUT_OK].ob_state;
    bool hit = mt_objc_find(app->about, 0, 1, x, y, &app->aes) == ABOUT_OK;

    if (!app->button_down && (state & OS_SELECTED) && hit) {
        finish_about(app);
        return;
    }
    unsigned short next = app->button_down && hit ? state | OS_SELECTED : state & ~OS_SELECTED;
    if (next != state)
        mt_objc_change(app->about, ABOUT_OK, 0, r->g_x, r->g_y, r->g_w, r->g_h, next, 1, &app->aes);
}

static void toggle_full(AesApp *app, AesSession *session)
{
    GRECT current, full;

    if (!mt_wind_get_grect(session->window, WF_CURRXYWH, &current, &app->aes) ||
        !mt_wind_get_grect(session->window, WF_FULLXYWH, &full, &app->aes))
        return;
    if (current.g_x == full.g_x && current.g_y == full.g_y &&
        current.g_w == full.g_w && current.g_h == full.g_h &&
        !mt_wind_get_grect(session->window, WF_PREVXYWH, &full, &app->aes))
        return;
    set_window_bounds(app, session, &full);
}

static void clear_launch(AesSession *session)
{
    session->launch_peer = 0;
    session->launch_token = 0;
    session->close_if_cancelled = false;
}

static void release_offer(AesApp *app, AesSession *session)
{
    if (session->close_if_cancelled) {
        close_session(app, session);
        return;
    }
    native_pty_close(session->pty);
    session->pty = NULL;
    clear_launch(session);
    set_title(app, session, "Waiting for a session");
}

static bool abandoned_offer(AesApp *app, AesSession *session)
{
    if (!session->launch_peer)
        return false;
    int32_t endpoint = mt_appl_peer_endpoint(session->launch_peer, &app->aes);
    /* A launcher that opened the slave did so before retiring the exchange.
     * Read the sticky flag after checking identity so its handoff wins. */
    int32_t opened = native_pty_slave_opened(session->pty);
    if (opened > 0) {
        clear_launch(session);
        return false;
    }
    /* Legacy launchers use ordinary AES IDs, which are never recycled. */
    bool departed = endpoint == EFILNF ||
                    (session->launch_token && endpoint >= 0 && (uint32_t)endpoint != session->launch_token);
    return opened == 0 && departed;
}

static void cancel_launch(AesApp *app, short sender, uint32_t token)
{
    for (AesSession *session = app->sessions; session; session = session->next) {
        if (session->launch_peer != sender || session->launch_token != token ||
            native_pty_slave_opened(session->pty) != 0)
            continue;
        release_offer(app, session);
        return;
    }
}

static int32_t reply_to_launch(AesApp *app, short sender, uint32_t token, const char *path)
{
    uint8_t reply[PTOS_TOSRUN_PREFIX_BYTES + sizeof("V:/dev/pts/4294967295")];
    size_t bytes = path ? strlen(path) + 1 : 0;
    if (!token)
        return mt_appl_write(sender, PTOS_AV_STARTED, (const uint8_t *)path, bytes, &app->aes);
    if (bytes > sizeof(reply) - PTOS_TOSRUN_PREFIX_BYTES)
        return -1;
    ptos_tosrun_prefix(reply, token);
    if (bytes)
        memcpy(reply + PTOS_TOSRUN_PREFIX_BYTES, path, bytes);
    return mt_appl_write(sender, PTOS_AV_STARTED, reply, PTOS_TOSRUN_PREFIX_BYTES + bytes, &app->aes);
}

static bool is_emucon(const char *path)
{
    const char *name = path;

    for (; *path; ++path)
        if (*path == ':' || *path == '/' || *path == '\\')
            name = path + 1;
    static const char emucon[] = "EMUCON.TOS";
    for (size_t i = 0; i < sizeof(emucon); ++i)
        if (toupper((unsigned char)name[i]) != emucon[i])
            return false;
    return true;
}

static void handle_va_start(AesApp *app, const struct AES_MESSAGE_INFO *info,
                            const uint8_t *message)
{
    size_t bytes = info->size;
    uint32_t token;
    if (info->sender <= 0 || !ptterm_va_start_unwrap(&message, &bytes, &token))
        return;
    if (!bytes && info->name == PTOS_VA_START) {
        cancel_launch(app, info->sender, token);
        return;
    }
    const char *program = ptterm_va_start_program(info->name, message, bytes);
    if (!program)
        return;
    if (token) {
        int32_t endpoint = mt_appl_peer_endpoint(info->sender, &app->aes);
        if (endpoint < 0 || (uint32_t)endpoint != token)
            return;
    }

    AesSession *session = top_session(app);
    if (session)
        app->current = session;
    else
        session = app->current;
    bool new_window = !session || session->launch_peer || native_pty_slave_opened(session->pty) != 0;
    if (new_window)
        session = open_session(app);
    if (session && !session->pty)
        session->pty = native_pty_open(app->loop, session->terminal, session->view.rows, session->view.cols);
    if (!session || !session->pty) {
        reply_to_launch(app, info->sender, token, NULL);
        return;
    }

    session->close_if_cancelled = new_window;
    if (is_emucon(program) && !native_pty_set_emucon(session->pty)) {
        reply_to_launch(app, info->sender, token, NULL);
        release_offer(app, session);
        return;
    }
    if (reply_to_launch(app, info->sender, token, native_pty_slave_path(session->pty)) == 0) {
        session->launch_peer = info->sender;
        session->launch_token = token;
        set_title(app, session, program);
        if (mt_wind_set_int(session->window, WF_TOP, 0, &app->aes))
            app->current = session;
        update_mode_menu(app);
    } else if (native_pty_slave_opened(session->pty) == 0) {
        release_offer(app, session);
    } else {
        clear_launch(session);
    }
}

static void app_message(AesApp *app, const struct AES_MESSAGE_INFO *info,
                        const uint8_t *message)
{
    short words[8];

    /* AES handles provenance for lifecycle messages. */
    if (info->name == AP_TERM) {
        app->running = false;
        return;
    }
    if (info->name == PTOS_VA_START || info->name == PTOS_VA_STARTVE) {
        handle_va_start(app, info, message);
        return;
    }
    if (info->size != sizeof(words))
        return;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i)
        words[i] = (int16_t)((uint16_t)message[2 * i] << 8 | message[2 * i + 1]);

    if (info->name != (uint16_t)words[0])
        return;
    if (info->name == MN_SELECTED) {
        if (words[3] == DESK_TITLE || words[3] == FILE_TITLE)
            mt_menu_tnormal(app->menu, words[3], 1, &app->aes);
        if (words[3] == DESK_TITLE && words[4] == DESK_ABOUT)
            open_about(app);
        else if (words[3] == FILE_TITLE && words[4] == FILE_QUIT)
            app->running = false;
        else if (words[3] == TERMINAL_TITLE || words[3] == ENCODING_TITLE)
            select_mode(app, words[3], words[4]);
        return;
    }
    AesSession *session = find_session(app, words[3]);
    if (!session)
        return;

    GRECT rect = {words[4], words[5], words[6], words[7]};
    switch (info->name) {
    case WM_REDRAW:
        session->view.repaint_all = true;
        break;
    case WM_MOVED:
    case WM_SIZED:
        set_window_bounds(app, session, &rect);
        break;
    case WM_FULLED:
        toggle_full(app, session);
        break;
    case WM_TOPPED:
        if (mt_wind_set_int(session->window, WF_TOP, 0, &app->aes))
            app->current = session;
        update_mode_menu(app);
        break;
    case WM_CLOSED:
        close_session(app, session);
        break;
    }
}

static void app_event(uint32_t events, const struct EVNT_MULTI_OUTPUT *output,
                      const uint8_t *message, void *data)
{
    AesApp *app = data;

    if (events & MU_MESAG)
        app_message(app, &output->message, message);
    if (events & MU_BUTTON)
        app->button_down = (output->buttons & LEFT_BUTTON) != 0;
    if (!app->running)
        return;
    if (!app->show_about) {
        if (events & MU_KEYBD) {
            uint8_t key = (uint8_t)output->key;
            uint8_t upper = key & ~0x20;
            if ((output->modifiers & K_CTRL) && upper >= 'A' && upper <= 'Z')
                key &= 0x1f;
            AesSession *session = top_session(app);
            if (!session)
                return;
            app->current = session;
            if (key) {
                native_pty_key(session->pty, key);
            } else {
                enum { SCAN_UP = 0x48, SCAN_LEFT = 0x4b, SCAN_RIGHT = 0x4d, SCAN_DOWN = 0x50 };
                static const VTermKey arrows[] = {
                    [SCAN_UP] = VTERM_KEY_UP, [SCAN_LEFT] = VTERM_KEY_LEFT,
                    [SCAN_RIGHT] = VTERM_KEY_RIGHT, [SCAN_DOWN] = VTERM_KEY_DOWN
                };
                unsigned scan = (uint16_t)output->key >> 8;
                if (scan <= SCAN_DOWN && arrows[scan] != VTERM_KEY_NONE)
                    native_pty_arrow(session->pty, arrows[scan]);
            }
        }
        return;
    }

    if ((events & MU_KEYBD) && ((output->key & 0xff) == '\r' || (output->key & 0xff) == 27))
        finish_about(app);
    else if (events & MU_BUTTON)
        about_button(app, output->x, output->y);
}

const char *aes_app_open(AesApp *app)
{
    *app = (AesApp){0};
    app->id = mt_appl_init(&app->aes);
    if (app->id < 0)
        return "could not initialize AES";

    if (!mt_shel_write(SWM_NEWMSG, NM_APTERM, 0, NULL, NULL, &app->aes))
        return "could not enable AES shutdown messages";
    app->loop = aes_loop_create(&app->aes);
    if (!app->loop)
        return "could not allocate the AES event loop";
    if (!mt_rsrc_load("PTTERM.RSC", &app->aes))
        return "could not load PTTERM.RSC";
    app->resource_loaded = true;
    if (!mt_rsrc_gaddr(R_TREE, ABOUT_TREE, &app->about, &app->aes) ||
        !mt_rsrc_gaddr(R_TREE, MENU_TREE, &app->menu, &app->aes))
        return "could not find the pt/Term resource trees";
    if (!mt_menu_bar(app->menu, MENU_INSTALL, &app->aes))
        return "could not install the pt/Term menu";
    app->menu_installed = true;

    AesSession *session = open_session(app);
    if (!session)
        return "could not open a terminal window and PTY";
    vdi_terminal_draw(&session->view, session->terminal, session->window, &app->aes);

    app->running = true;
    return NULL;
}

int32_t aes_app_step(AesApp *app, int64_t milliseconds)
{
    /* An endpoint can disappear while the terminal is idle and the slave has
     * never been opened. Only unresolved offers need a periodic wakeup. */
    enum { OFFER_CHECK_INTERVAL = 100 };
    if (milliseconds < 0 || milliseconds > OFFER_CHECK_INTERVAL) {
        for (AesSession *session = app->sessions; session; session = session->next)
            if (session->launch_peer) {
                milliseconds = OFFER_CHECK_INTERVAL;
                break;
            }
    }
    struct EVNT_MULTI_OPTS options = {.milliseconds = milliseconds, .clicks = 1,
                                     .button_mask = LEFT_BUTTON,
                                     .button_state = app->button_down ? 0 : LEFT_BUTTON};
    uint32_t events = MU_MESAG | MU_KEYBD | MU_BUTTON;
    if (milliseconds >= 0)
        events |= MU_TIMER;
    int32_t ready = aes_loop_step(app->loop, events, &options, app_event, app);
    if (!app->running)
        return ready;
    for (AesSession *session = app->sessions, *next; session; session = next) {
        next = session->next;
        if (session->layout_failed) {
            close_session(app, session);
            if (!app->running)
                return EGENRL;
            continue;
        }
        if (session->pty && !native_pty_active(session->pty)) {
            set_title(app, session, native_pty_error(session->pty) ? "PTY I/O error" : "PTY disconnected");
            native_pty_close(session->pty);
            session->pty = NULL;
            clear_launch(session);
        } else if (abandoned_offer(app, session)) {
            release_offer(app, session);
            continue;
        }
        if (!app->show_about)
            vdi_terminal_draw(&session->view, session->terminal, session->window, &app->aes);
    }
    return ready;
}

void aes_app_close(AesApp *app)
{
    finish_about(app);
    while (app->sessions)
        close_session(app, app->sessions);
    if (app->menu_installed)
        mt_menu_bar(app->menu, MENU_REMOVE, &app->aes);
    if (app->resource_loaded)
        mt_rsrc_free(&app->aes);
    if (app->loop)
        aes_loop_destroy(app->loop);
    if (app->id >= 0)
        mt_appl_exit(&app->aes);
}
