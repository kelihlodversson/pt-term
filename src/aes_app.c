/* SPDX-License-Identifier: GPL-3.0-only */

#include <stdio.h>
#include <string.h>

#include <gemerror.h>
#include <libvdi_display.h>

#include "aes_app.h"
#include "av_start.h"

/* Tree and object indexes in resources/build-rsc.py. */
enum { ABOUT_TREE, MENU_TREE };
enum { WINDOW_KIND = NAME | CLOSER | FULLER | MOVER | SIZER };
enum { ABOUT_OK = 3, DESK_TITLE = 3, FILE_TITLE = 4, DESK_ABOUT = 8, FILE_QUIT = 9 };

static bool layout_terminal(AesApp *app)
{
    GRECT work;
    if (!mt_wind_get_grect(app->window, WF_WORKXYWH, &work, &app->aes))
        return false;
    if (!vdi_terminal_layout(&app->view, &work) || !app->terminal)
        return true;
    return terminal_resize(app->terminal, app->view.rows, app->view.cols) &&
           native_pty_resize(app->pty, app->view.rows, app->view.cols);
}

static void set_window_bounds(AesApp *app, const GRECT *bounds)
{
    if (mt_wind_set_grect(app->window, WF_CURRXYWH, bounds, &app->aes) &&
        !layout_terminal(app))
        app->layout_failed = true;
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

static void toggle_full(AesApp *app)
{
    GRECT current, full;

    if (!mt_wind_get_grect(app->window, WF_CURRXYWH, &current, &app->aes) ||
        !mt_wind_get_grect(app->window, WF_FULLXYWH, &full, &app->aes))
        return;
    if (current.g_x == full.g_x && current.g_y == full.g_y &&
        current.g_w == full.g_w && current.g_h == full.g_h &&
        !mt_wind_get_grect(app->window, WF_PREVXYWH, &full, &app->aes))
        return;
    set_window_bounds(app, &full);
}

static void handle_va_start(AesApp *app, const struct AES_MESSAGE_INFO *info,
                            const uint8_t *message)
{
    if (info->sender <= 0)
        return;
    if (!info->size) {
        if (app->launch_peer == info->sender)
            app->launch_peer = 0;
        return;
    }
    if (info->size > PTTERM_PATH_MAX || !*message ||
        memchr(message, 0, info->size) != message + info->size - 1)
        return;

    if (!native_pty_active(app->pty)) {
        NativePty *pty = native_pty_open(app->loop, app->terminal, app->view.rows, app->view.cols);
        if (pty) {
            native_pty_close(app->pty);
            app->pty = pty;
            app->launch_peer = 0;
        }
    }
    if (app->launch_peer || !native_pty_active(app->pty)) {
        mt_appl_write(info->sender, PTTERM_AV_STARTED, NULL, 0, &app->aes);
        return;
    }

    const char *path = native_pty_slave_path(app->pty);
    if (mt_appl_write(info->sender, PTTERM_AV_STARTED, (const uint8_t *)path,
                      strlen(path) + 1, &app->aes) == 0) {
        app->launch_peer = info->sender;
        snprintf(app->title, sizeof(app->title), "pt/Term - %s", (const char *)message);
        mt_wind_set_ptr(app->window, WF_NAME, app->title, &app->aes);
        mt_wind_set_int(app->window, WF_TOP, 0, &app->aes);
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
    if (info->name == PTTERM_VA_START) {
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
        return;
    }
    if (words[3] != app->window)
        return;

    GRECT rect = {words[4], words[5], words[6], words[7]};
    switch (info->name) {
    case WM_REDRAW:
        app->view.repaint_all = true;
        break;
    case WM_MOVED:
    case WM_SIZED:
        set_window_bounds(app, &rect);
        break;
    case WM_FULLED:
        toggle_full(app);
        break;
    case WM_TOPPED:
        mt_wind_set_int(app->window, WF_TOP, 0, &app->aes);
        break;
    case WM_CLOSED:
        app->running = false;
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
        if ((events & MU_KEYBD) && (output->key & 0xff) > 0 && (output->key & 0xff) < 0x80)
            native_pty_key(app->pty, (uint8_t)output->key);
        return;
    }

    if ((events & MU_KEYBD) && ((output->key & 0xff) == '\r' || (output->key & 0xff) == 27))
        finish_about(app);
    else if (events & MU_BUTTON)
        about_button(app, output->x, output->y);
}

const char *aes_app_open(AesApp *app)
{
    GRECT desktop, work;
    VDI_DISPLAY_METRICS display;

    *app = (AesApp){.window = -1};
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

    if (vdi_display_metrics(&display) != 0 || !vdi_terminal_open(&app->view, &app->aes) ||
        !mt_wind_get_grect(0, WF_WORKXYWH, &desktop, &app->aes))
        return "could not query the GEM desktop";

    GRECT bounds = {desktop.g_x + desktop.g_w / 8, desktop.g_y + desktop.g_h / 8,
                    desktop.g_w * 3 / 4, desktop.g_h * 3 / 4};
    app->window = mt_wind_create_grect(WINDOW_KIND, &desktop, &app->aes);
    if (app->window < 0 || !mt_wind_calc_grect(WC_WORK, WINDOW_KIND, &bounds, &work, &app->aes))
        return "could not calculate the terminal work area";
    vdi_terminal_layout(&app->view, &work);
    app->terminal = terminal_create(app->view.rows, app->view.cols, &vdi_terminal_callbacks, &app->view);
    if (!app->terminal)
        return "could not create the terminal model";
    app->pty = native_pty_open(app->loop, app->terminal, app->view.rows, app->view.cols);
    if (!app->pty)
        return "could not open a native PTY at V:/dev/ptmx";
    snprintf(app->title, sizeof(app->title), "pt/Term - %s", native_pty_slave_path(app->pty));
    if (!mt_wind_set_ptr(app->window, WF_NAME, app->title, &app->aes) ||
        !mt_wind_open_grect(app->window, &bounds, &app->aes))
        return "could not open the pt/Term window";
    app->window_open = true;
    if (!layout_terminal(app))
        return "could not query the terminal work area";
    vdi_terminal_draw(&app->view, app->terminal, app->window, &app->aes);

    app->running = true;
    return NULL;
}

int32_t aes_app_step(AesApp *app, int64_t milliseconds)
{
    struct EVNT_MULTI_OPTS options = {.milliseconds = milliseconds, .clicks = 1,
                                     .button_mask = LEFT_BUTTON,
                                     .button_state = app->button_down ? 0 : LEFT_BUTTON};
    uint32_t events = MU_MESAG | MU_KEYBD | MU_BUTTON;
    if (milliseconds >= 0)
        events |= MU_TIMER;
    bool was_active = native_pty_active(app->pty);
    int32_t ready = aes_loop_step(app->loop, events, &options, app_event, app);
    if (was_active && !native_pty_active(app->pty)) {
        const char *status = native_pty_error(app->pty) ? "PTY I/O error" : "PTY disconnected";
        snprintf(app->title, sizeof(app->title), "pt/Term - %s", status);
        mt_wind_set_ptr(app->window, WF_NAME, app->title, &app->aes);
    }
    if (app->layout_failed)
        return EGENRL;
    if (app->running && !app->show_about)
        vdi_terminal_draw(&app->view, app->terminal, app->window, &app->aes);
    return ready;
}

void aes_app_close(AesApp *app)
{
    finish_about(app);
    if (app->window_open)
        mt_wind_close(app->window, &app->aes);
    if (app->window >= 0)
        mt_wind_delete(app->window, &app->aes);
    if (app->menu_installed)
        mt_menu_bar(app->menu, MENU_REMOVE, &app->aes);
    if (app->resource_loaded)
        mt_rsrc_free(&app->aes);
    if (app->pty)
        native_pty_close(app->pty);
    if (app->terminal)
        terminal_destroy(app->terminal);
    if (app->loop)
        aes_loop_destroy(app->loop);
    vdi_terminal_close(&app->view);
    if (app->id >= 0)
        mt_appl_exit(&app->aes);
}
