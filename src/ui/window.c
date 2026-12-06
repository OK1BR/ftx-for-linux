/* window.c — see window.h.  The QSO logic follows WSJT-X v3.0.2
 * widgets/mainwindow.cpp (processMessage, the Rx-frequency pane rule,
 * write_all) for FT8/FT4 without special operating activities.
 * Copyright (C) 2026 Richard Fakenberg, OK1BR.  GPL-3.0-or-later. */
#include "window.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/bands.h"
#include "app/cty.h"
#include "app/heard.h"
#include "app/messages.h"
#include "app/rx_engine.h"
#include "app/tci_client.h"
#include "app/tx_engine.h"
#include "app/pskreporter.h"
#include "app/wsjtx_udp.h"
#include "decode_list.h"
#include "preferences.h"
#include "qso_panel.h"
#include "status_bar.h"
#include "waterfall.h"

/* mainwindow.h */
enum { CALLING, REPLYING, REPORT, ROGER_REPORT, ROGERS, SIGNOFF };

#define TX_UNAVAILABLE  "Not connected to the radio"
#define LOG_UNAVAILABLE "Logging is off — Preferences › Logging"
#define LOG_NO_QSO      "No QSO to log — double-click a decode first"

struct _FtxWindow {
  AdwApplicationWindow parent_instance;
  FtxSettings    *s;
  FtxRxEngine    *eng;
  FtxCty         *cty;           /* country from the call prefix; NULL = no cty.dat */
  char           *cty_path;
  FtxTxEngine    *tx;
  ftx_pack77_ctx *pc;
  FtxWsjtxUdp    *udp;           /* WSJT-X UDP to log-for-linux                    */
  GHashTable     *b4;            /* calls the logger highlighted as worked before   */
  GHashTable     *newdx;         /* calls the logger highlighted as a new DXCC entity */
  FtxHeard       *heard;         /* the locator each station decoded last sent      */
  char            udp_host_live[64]; int udp_port_live;   /* what the client runs with */
  gboolean        logger_replied;
  guint           logged_count;
  char            qso_call[16];  /* the QSO being worked (for time on / logged once) */
  char            rpt_sent[8];   /* m_rptSent: the report in the message we transmitted */
  gint64          qso_on_us;     /* m_dateTimeQSOOn                                 */
  gboolean        qso_logged;
  gboolean        rr73_owes_73;  /* contest: his RR73 closed the QSO without our 73; one goes out if he repeats it */
  int             rr73_nutc;     /* the period that RR73 came in                    */
  FtxPskReporter *psk;           /* spotting to PSK Reporter                        */
  gboolean        psk_on;        /* spotting now: enabled, radio connected, station set */
  gint64          dial_changed_us;   /* when the dial last moved (real time)        */

  GtkWidget *toasts, *dial, *modelab, *title, *band_dd, *mode_dd, *monitor_btn, *paned, *lists, *line;
  GtkWidget *contest_dd, *contest_badge;    /* the Normal / Contest switch and its sign beside the dial */
  FtxWaterfall  *wf;
  FtxDecodeList *band, *rxl;
  FtxQsoPanel   *qso;
  FtxStatusBar  *sb;
  guint tick_id;

  gboolean connecting, connected;
  double   dial_hz;
  gboolean band_syncing;      /* the band drop-down is following the dial      */
  int      cur_band;          /* band of the dial last seen, G_MININT = none yet */
  guint    digu_src;          /* pending modulation:digu after a retune        */
  int      digu_tries;

  /* QSO state (WSJT-X names) */
  char     his_call[16], his_grid[8], rpt_rcvd[8];
  int      progress;          /* m_QSOProgress */
  int      ntx;               /* m_ntx 1..6    */
  gboolean calling_cq;        /* m_bCallingCQ  */
  gboolean tx_first;          /* m_txFirst     */
  FtxStdMsgs msgs;

  /* transmitting (WSJT-X names where they exist) */
  gboolean radio_keyed;       /* trx or tune reported by the radio        */
  gint64   unkeyed_at_us;     /* when it last unkeyed                     */
  gboolean tx_enabled;        /* m_auto                                   */
  gboolean transmitting;      /* keyed by us right now                    */
  gboolean tuning;
  gint64   tx_period_idx;     /* the period (epoch / period) we last started in */
  char     tx_msg_now[38];    /* m_currentMessage                         */
  int      tx_ntx_now;
  char     last_sent[38];     /* m_lastMessageSent                        */
  int      watchdog_count;    /* consecutive transmissions of the same message */
  char     watchdog_msg[38];
  int      rep_count;         /* transmissions of the same step: Tx6, or TxN to rep_call */
  int      rep_ntx;
  char     rep_call[16];
  char     tx_note[96];       /* why TX switched itself off, until the operator acts */

  /* last period statistics */
  int      last_nutc;
  FILE    *all_txt;

  /* the period line under the waterfall */
  double   line_frac;
  gboolean line_tx;
};

G_DEFINE_FINAL_TYPE(FtxWindow, ftx_window, ADW_TYPE_APPLICATION_WINDOW)

static void gen_messages(FtxWindow *win);
static void update_card(FtxWindow *win);
static void halt_tx(FtxWindow *win);
static void disable_tx(FtxWindow *win);

/* ---- helpers --------------------------------------------------------------- */

static void toast(FtxWindow *win, const char *text)
{
  adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(win->toasts), adw_toast_new(text));
}

static double period_s(FtxWindow *win) { return win->s->ft4 ? 7.5 : 15.0; }
static double bandwidth_hz(FtxWindow *win) { return win->s->ft4 ? 4 * 12000.0 / 576 : 50.0; }   /* 4 tones x 20.83 Hz / 8 x 6.25 Hz */

static const char *band_name(double hz)
{
  static const struct { double lo, hi; const char *name; } bands[] = {
    { 1.8e6, 2.0e6, "160 m" }, { 3.5e6, 4.0e6, "80 m" }, { 5.25e6, 5.45e6, "60 m" }, { 7.0e6, 7.3e6, "40 m" },
    { 10.1e6, 10.15e6, "30 m" }, { 14.0e6, 14.35e6, "20 m" }, { 18.068e6, 18.168e6, "17 m" }, { 21.0e6, 21.45e6, "15 m" },
    { 24.89e6, 24.99e6, "12 m" }, { 28.0e6, 29.7e6, "10 m" }, { 50e6, 54e6, "6 m" }, { 70e6, 70.5e6, "4 m" },
    { 144e6, 148e6, "2 m" }, { 430e6, 440e6, "70 cm" },
  };
  for (gsize i = 0; i < G_N_ELEMENTS(bands); i++)
    if (hz >= bands[i].lo && hz <= bands[i].hi) return bands[i].name;
  return NULL;
}

static void update_title(FtxWindow *win)
{
  char sub[96];
  if (win->s->call[0]) snprintf(sub, sizeof sub, "%s · %s", win->s->call, win->s->grid[0] ? win->s->grid : "no grid");
  else snprintf(sub, sizeof sub, "no station set — Preferences › Station");
  adw_window_title_set_subtitle(ADW_WINDOW_TITLE(win->title), sub);
}

static void update_dial(FtxWindow *win)
{
  char t[32];
  if (win->dial_hz > 0) {
    long hz = (long)(win->dial_hz + 0.5);
    snprintf(t, sizeof t, "%ld.%03ld.%03ld", hz / 1000000, (hz / 1000) % 1000, hz % 1000);
  } else {
    snprintf(t, sizeof t, "—.———.———");
  }
  gtk_label_set_text(GTK_LABEL(win->dial), t);
  const char *mode = win->connected ? ftx_rx_engine_mode(win->eng) : "";
  const char *band = band_name(win->dial_hz);
  char *up = g_ascii_strup(mode, -1);
  snprintf(t, sizeof t, "%s%s%s", band ? band : "", band && up[0] ? " · " : "", up);
  gtk_label_set_text(GTK_LABEL(win->modelab), t);
  g_free(up);
  update_title(win);
}

/* Both decode panes and the waterfall: the menu's Clear decodes, and what a
 * band or mode change does — the old decodes belong to another band or mode
 * (Richard 2026-11-09: "pásmo a režim musí vynulovat band a rx logy"). */
static void clear_decodes(FtxWindow *win)
{
  ftx_decode_list_clear(win->band);
  ftx_decode_list_clear(win->rxl);
  ftx_decode_list_set_note(win->band, "");        /* "21 decodes · 150500" was the old band's */
  ftx_waterfall_clear(win->wf);
  if (win->udp) ftx_wsjtx_udp_clear(win->udp);     /* WSJT-X: Clear when the Band Activity is erased */
  if (win->b4) g_hash_table_remove_all(win->b4);  /* worked-before is per band and mode (Richard 2026-11-09) */
  if (win->newdx) g_hash_table_remove_all(win->newdx);
}

/* ---- log-for-linux over WSJT-X UDP ------------------------------------------- */

static void logger_status(FtxWindow *win)
{
  char buf[160];
  if (!win->s->udp_enable) {
    ftx_status_bar_set_logger(win->sb, "● logger off", FTX_STATUS_DIM);
  } else if (!win->udp || !ftx_wsjtx_udp_running(win->udp)) {
    ftx_status_bar_set_logger(win->sb, "● logger: UDP socket failed", FTX_STATUS_ERROR);
  } else {
    snprintf(buf, sizeof buf, "● log-for-linux %s:%d · %u logged%s", win->s->udp_host, win->s->udp_port,
             win->logged_count, win->logger_replied ? "" : " · no reply yet");
    ftx_status_bar_set_logger(win->sb, buf, win->logger_replied ? FTX_STATUS_OK : FTX_STATUS_DIM);
  }
}

static void update_log_button(FtxWindow *win)
{
  gboolean ok = win->s->udp_enable && win->his_call[0];
  ftx_qso_panel_set_log_available(win->qso, ok, win->s->udp_enable ? LOG_NO_QSO : LOG_UNAVAILABLE);
}

/* Status (type 1) as MessageClient::status_update; log-for-linux answers one
 * with a Highlight for the DX call (worked before or new). */
static void send_status(FtxWindow *win)
{
  if (!win->udp || !ftx_wsjtx_udp_running(win->udp)) return;
  char rpt[8];
  snprintf(rpt, sizeof rpt, "%+03d", ftx_qso_panel_get_report(win->qso));
  const char *mode = win->s->ft4 ? "FT4" : "FT8";
  FtxWsjtxStatus st = {
    .dial_hz = (guint64)(win->dial_hz + 0.5), .mode = mode, .dx_call = win->his_call, .report = rpt, .tx_mode = mode,
    .tx_enabled = win->tx_enabled, .transmitting = win->transmitting, .decoding = FALSE,
    .rx_df = (guint32)win->s->rx_hz, .tx_df = (guint32)win->s->tx_hz,
    .de_call = win->s->call, .de_grid = win->s->grid, .dx_grid = win->his_grid, .watchdog = FALSE,
    .sub_mode = "", .fast_mode = FALSE, .special_op = 0, .freq_tol = 0xffffffffU,
    .tr_period = (guint32)period_s(win), .config_name = "Default", .tx_message = win->msgs.tx[win->ntx - 1],
  };
  ftx_wsjtx_udp_status(win->udp, &st);
}

/* QSO Logged + Logged ADIF for the QSO on the console.  WSJT-X logs the dial
 * plus the Tx audio offset as the frequency and the report in our Tx2/Tx3 as
 * RST sent; time on is when our first message to him went out. */
static void log_qso(FtxWindow *win, gboolean automatic)
{
  if (!win->his_call[0]) { toast(win, LOG_NO_QSO); return; }
  if (!win->s->udp_enable || !win->udp || !ftx_wsjtx_udp_running(win->udp)) { toast(win, LOG_UNAVAILABLE); return; }
  const gint64 now_s = g_get_real_time() / 1000000;
  const gboolean same = strcmp(win->qso_call, win->his_call) == 0 && win->qso_on_us > 0;
  char rpt[8], pwr[16] = "";
  if (win->rpt_sent[0]) g_strlcpy(rpt, win->rpt_sent, sizeof rpt);        /* what we transmitted */
  else snprintf(rpt, sizeof rpt, "%+03d", ftx_qso_panel_get_report(win->qso));   /* nothing sent yet: the console */
  int w = win->connected ? ftx_rx_engine_drive(win->eng) : 0;
  if (w > 0) snprintf(pwr, sizeof pwr, "%d", w);
  int b = ftx_band_for_hz(win->dial_hz);
  const char *band = b >= 0 ? ftx_bands[b].key : "";
  FtxWsjtxQso q = {
    .on_s = same ? win->qso_on_us / 1000000 : now_s - (gint64)period_s(win), .off_s = now_s,
    .dx_call = win->his_call, .dx_grid = win->his_grid,
    .freq_hz = (guint64)(win->dial_hz + 0.5) + (guint64)win->s->tx_hz, .mode = win->s->ft4 ? "FT4" : "FT8",
    .rst_sent = rpt, .rst_rcvd = win->rpt_rcvd, .tx_power = pwr, .comments = "", .name = "",
    .op_call = "", .my_call = win->s->call, .my_grid = win->s->grid, .exch_sent = "", .exch_rcvd = "", .prop_mode = "",
  };
  ftx_wsjtx_udp_qso_logged(win->udp, &q, band);
  win->qso_logged = TRUE;
  win->logged_count++;
  char t[120];
  snprintf(t, sizeof t, "%s %s · %s · %s → log-for-linux", automatic ? "Logged" : "Log QSO:", win->his_call,
           band[0] ? band : "?", q.mode);
  toast(win, t);
  logger_status(win);
}

/* log-for-linux's answer to a Status or a Decode: yellow = worked before on
 * this band and mode, magenta (WSJT-X's "New DXCC") = the station's entity is
 * new on this band and mode, green = a new call, an invalid colour clears.
 * The verdict for a Decode arrives after its line was added, so the lines of
 * the running period are marked here; later periods read the sets. */
static void on_highlight(const char *call, gboolean bg_valid, const guint8 rgb[3], gboolean last_only, gpointer user)
{
  (void)last_only;
  FtxWindow *win = user;
  win->logger_replied = TRUE;
  if (!call || !call[0] || strcmp(call, "CLEARALL!") == 0) {
    if (!call || !call[0] || call[0] == 'C') { g_hash_table_remove_all(win->b4); g_hash_table_remove_all(win->newdx); }
    logger_status(win);
    return;
  }
  const gboolean greenish = bg_valid && rgb[1] > rgb[0] + 40 && rgb[1] > rgb[2] + 40;
  const gboolean magenta = bg_valid && rgb[0] > rgb[1] + 40 && rgb[2] > rgb[1] + 40;
  if (magenta) {
    g_hash_table_add(win->newdx, g_strdup(call));
    g_hash_table_remove(win->b4, call);
  } else if (bg_valid && !greenish) {
    g_hash_table_add(win->b4, g_strdup(call));
    g_hash_table_remove(win->newdx, call);
  } else {
    g_hash_table_remove(win->b4, call);
    if (!bg_valid) g_hash_table_remove(win->newdx, call);     /* green speaks of the call, not of its country */
  }
  const gboolean b4 = win->s->dim_b4 && g_hash_table_contains(win->b4, call);
  const gboolean nd = win->s->tag_dxcc && g_hash_table_contains(win->newdx, call);
  ftx_decode_list_mark(win->band, call, b4, nd);
  ftx_decode_list_mark(win->rxl, call, b4, nd);
  logger_status(win);
}

static void on_halt_request(gboolean auto_only, gpointer user)
{
  FtxWindow *win = user;
  if (auto_only) disable_tx(win); else halt_tx(win);
  toast(win, "Halt TX requested by the logger");
}

/* Start, restart or stop the UDP client to match Preferences › Logging. */
static void logger_apply(FtxWindow *win)
{
  if (!win->udp) return;
  const gboolean running = ftx_wsjtx_udp_running(win->udp);
  const gboolean same = strcmp(win->udp_host_live, win->s->udp_host) == 0 && win->udp_port_live == win->s->udp_port;
  if (win->s->udp_enable && (!running || !same)) {
    GError *err = NULL;
    win->logger_replied = FALSE;
    if (!ftx_wsjtx_udp_start(win->udp, win->s->udp_host, (guint16)win->s->udp_port, &err)) {
      g_warning("wsjtx udp: %s", err ? err->message : "start failed");
      g_clear_error(&err);
    } else {
      g_strlcpy(win->udp_host_live, win->s->udp_host, sizeof win->udp_host_live);
      win->udp_port_live = win->s->udp_port;
      send_status(win);
    }
  } else if (!win->s->udp_enable && running) {
    ftx_wsjtx_udp_stop(win->udp);
  }
  logger_status(win);
  update_log_button(win);
}

/* ---- PSK Reporter ------------------------------------------------------------- */

static gboolean psk_station_ok(FtxWindow *win) { return win->s->call[0] && ftx_msg_is_grid(win->s->grid); }

static void psk_status(FtxWindow *win)
{
  if (!win->psk || !win->s->psk_enable) { ftx_status_bar_set_psk(win->sb, NULL, FTX_STATUS_DIM, NULL); return; }
  FtxPskState st;
  ftx_pskreporter_get_state(win->psk, &st);
  char buf[96], tip[400];
  if (!psk_station_ok(win)) {
    ftx_status_bar_set_psk(win->sb, "● PSK Reporter: set callsign and grid", FTX_STATUS_ERROR,
                           "Spotting needs your callsign and a grid locator — Preferences › Station");
    return;
  }
  char last[48] = "no report sent yet";
  if (st.last_send_s > 0) {
    GDateTime *t = g_date_time_new_from_unix_utc(st.last_send_s);
    char *f = g_date_time_format(t, "last report %H:%M:%S UTC");
    g_strlcpy(last, f, sizeof last);
    g_free(f);
    g_date_time_unref(t);
  }
  snprintf(tip, sizeof tip, "%s · %u spot%s in %u report%s · %u queued · %s%s%s%s", win->s->psk_tcp ? "TCP" : "UDP",
           st.spots_sent, st.spots_sent == 1 ? "" : "s", st.packets_sent, st.packets_sent == 1 ? "" : "s", st.pending, last,
           win->psk_on ? "" : " · waiting for the radio", st.error ? " · " : "", st.error ? st.error : "");
  if (st.error) {
    ftx_status_bar_set_psk(win->sb, "● PSK Reporter: no connection", FTX_STATUS_ERROR, tip);
  } else {
    snprintf(buf, sizeof buf, "● PSK Reporter · %u spot%s", st.spots_sent, st.spots_sent == 1 ? "" : "s");
    ftx_status_bar_set_psk(win->sb, buf, win->psk_on && st.spots_sent > 0 ? FTX_STATUS_OK : FTX_STATUS_DIM, tip);
  }
}

static void on_psk_state(gpointer user) { psk_status(user); }

/* Spotting runs while it is switched on, the radio is connected and the
 * station is set (pskSetLocal); otherwise what is pending goes out and the
 * connection closes (mainwindow.cpp: sendReport (true) when it is disabled). */
static void psk_apply(FtxWindow *win)
{
  if (!win->psk) return;
  if (win->s->psk_enable && win->connected && psk_station_ok(win)) {
    ftx_pskreporter_set_tcp(win->psk, win->s->psk_tcp);
    ftx_pskreporter_set_local(win->psk, win->s->call, win->s->grid, win->s->psk_antenna, ftx_rx_engine_device(win->eng));
    win->psk_on = TRUE;
  } else if (win->psk_on) {
    win->psk_on = FALSE;
    ftx_pskreporter_send(win->psk, TRUE);
  }
  psk_status(win);
}

/* The UTC start of a decode's period as unix seconds, from the engine's own
 * date (WSJT-X's pskPost pairs the HHMMSS with today's date, which is a day
 * late for the last period before midnight). */
static gint64 period_start_s(const FtxRxDecode *d)
{
  GDateTime *t = g_date_time_new_utc(2000 + d->day / 10000, (d->day / 100) % 100, d->day % 100,
                                     d->nutc / 10000, (d->nutc / 100) % 100, d->nutc % 100);
  if (!t) return 0;
  const gint64 s = g_date_time_to_unix(t);
  g_date_time_unref(t);
  return s;
}

/* MainWindow::pskPost with its callers' conditions: a standard message that
 * is not a low-confidence ("?") decode and does not carry my own call and
 * grid (several instances on one station), with a grid or a CQ in it.  The
 * frequency is the dial of that period plus the audio offset; a period in
 * which the dial moved is not spotted (WSJT-X: nothing within 0.8 of a period
 * after a frequency change, and m_freqNominalPeriod). */
static void psk_post(FtxWindow *win, const FtxRxDecode *d)
{
  if (!win->psk_on) return;
  if (d->nap != 0 && d->qual < 0.17f) return;
  char mybase[16], grid4[5];
  ftx_msg_base_call(win->s->call, mybase, sizeof mybase);
  g_strlcpy(grid4, win->s->grid, sizeof grid4);
  if (strstr(d->msg, mybase) && strstr(d->msg, grid4)) return;
  if (!ftx_msg_is_standard(win->pc, d->msg)) return;
  const gint64 start_s = period_start_s(d);
  if (start_s <= 0 || d->dial_hz <= 0 || win->dial_changed_us >= start_s * G_USEC_PER_SEC) return;
  char call[16], grid[8];
  ftx_msg_de_call_and_grid(d->msg, call, grid);
  if (!call[0]) return;
  if (!ftx_msg_is_grid(grid) && strncmp(d->msg, "CQ ", 3) != 0 && !strstr(d->msg, " CQ ")) return;
  ftx_pskreporter_add(win->psk, call, grid, (guint64)(d->dial_hz + 0.5) + (guint64)(int)(d->freq + 0.5f),
                      d->ft4 ? "FT4" : "FT8", d->snr, start_s);
}

/* ---- band switcher: tuning the radio over TCI ------------------------------ */

/* The working frequency of the current mode on a band (Preferences ›
 * Frequencies; WSJT-X defaults), 0 = none.  In contest mode the band's
 * contest frequency, where one is set. */
static long working_hz(FtxWindow *win, int band)
{
  if (band < 0 || band >= FTX_NBANDS) return 0;
  if (win->s->contest) {
    int hz = win->s->ft4 ? win->s->contest_ft4[band] : win->s->contest_ft8[band];
    if (hz > 0) return hz;
  }
  return win->s->ft4 ? win->s->freq_ft4[band] : win->s->freq_ft8[band];
}

/* The drop-down shows the band the dial is on (nothing when out of band),
 * and works only while connected. */
static void sync_band_dd(FtxWindow *win)
{
  int b = win->connected ? ftx_band_for_hz(win->dial_hz) : -1;
  win->band_syncing = TRUE;
  gtk_drop_down_set_selected(GTK_DROP_DOWN(win->band_dd), b >= 0 ? (guint)b : GTK_INVALID_LIST_POSITION);
  win->band_syncing = FALSE;
  gtk_widget_set_sensitive(win->band_dd, win->connected);
}

static void tci_send(FtxWindow *win, const char *cmd)
{
  if (win->connected) ftx_tci_client_send(ftx_rx_engine_tci(win->eng), cmd);
}

static void cancel_digu(FtxWindow *win)
{
  if (win->digu_src) { g_source_remove(win->digu_src); win->digu_src = 0; }
}

/* DIGU goes out a moment after the vfo, not with it: sdr-for-linux restores
 * the band-stack mode on its next GUI tick once the dial has crossed into
 * another band, and a mode set before that tick is filed under the old band
 * and then overridden (gui.c band_apply / on_mode_toggled).  Sent once
 * unconditionally, then once more if the radio's echo still says otherwise. */
static gboolean send_digu(gpointer user)
{
  FtxWindow *win = user;
  win->digu_src = 0;
  if (!win->connected) return G_SOURCE_REMOVE;
  char *m = g_ascii_strdown(ftx_rx_engine_mode(win->eng), -1);
  const gboolean digu = strcmp(m, "digu") == 0;
  g_free(m);
  if (win->digu_tries == 0 || !digu) tci_send(win, "modulation:0,digu;");
  if (++win->digu_tries < 2) win->digu_src = g_timeout_add(700, send_digu, win);
  return G_SOURCE_REMOVE;
}

/* Put the radio on hz in DIGU (vfo:0,0 = VFO A; sdr-for-linux recentres its
 * panadapter when the dial leaves the span). */
static void tune_radio(FtxWindow *win, long hz)
{
  if (!win->connected || hz <= 0) return;
  if (win->transmitting || win->tuning) { toast(win, "Not while transmitting"); sync_band_dd(win); return; }
  char cmd[48];
  snprintf(cmd, sizeof cmd, "vfo:0,0,%ld;", hz);
  tci_send(win, cmd);
  cancel_digu(win);
  win->digu_tries = 0;
  win->digu_src = g_timeout_add(250, send_digu, win);
}

static void on_band(GObject *dd, GParamSpec *ps, gpointer user)
{
  (void)ps;
  FtxWindow *win = user;
  if (win->band_syncing) return;
  guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd));
  if (sel == GTK_INVALID_LIST_POSITION || sel >= FTX_NBANDS) return;
  /* Following the dial is not a request: GtkDropDown delivers the notify of
   * a programmatic set_selected after the handler that made it has returned
   * (seen headless 2026-11-09), so the flag alone would let a sync retune
   * the radio — e.g. yank a hand-tuned dial back to the working frequency. */
  if ((int)sel == ftx_band_for_hz(win->dial_hz)) return;
  long hz = working_hz(win, (int)sel);
  if (hz <= 0) {
    char t[120];
    snprintf(t, sizeof t, "No %s working frequency on %s — set one in Preferences › Frequencies",
             win->s->ft4 ? "FT4" : "FT8", ftx_bands[sel].name);
    toast(win, t);
    sync_band_dd(win);
    return;
  }
  tune_radio(win, hz);
}

/* ---- contest mode ------------------------------------------------------------
 * For contests worked with the standard messages (the FT Challenge: grid and
 * report).  The message formats and the sequencer stay as they are; while
 * the switch is on the CQ carries the tag ("CQ FTC OK1BR JO70"), a QSO always
 * starts with Tx1 (the partner's distance points come from our grid), the
 * band switcher uses the contest frequencies, and — a setting — the partner's
 * RR73 completes the QSO without our 73. */

/* The drop-down and the sign beside the dial follow [state] contest and the tag. */
static void sync_contest(FtxWindow *win)
{
  const gboolean on = win->s->contest != FALSE;
  if (gtk_drop_down_get_selected(GTK_DROP_DOWN(win->contest_dd)) != (on ? 1u : 0u))
    gtk_drop_down_set_selected(GTK_DROP_DOWN(win->contest_dd), on ? 1 : 0);
  char t[32];
  if (ftx_msg_cq_tag_ok(win->s->contest_tag)) snprintf(t, sizeof t, "CONTEST · %s", win->s->contest_tag);
  else snprintf(t, sizeof t, "CONTEST");
  gtk_label_set_text(GTK_LABEL(win->contest_badge), t);
  gtk_widget_set_visible(win->contest_badge, on);
}

static void on_contest(GObject *dd, GParamSpec *ps, gpointer user)
{
  (void)ps;
  FtxWindow *win = user;
  const gboolean on = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd)) == 1;
  if (on == (win->s->contest != FALSE)) return;        /* following the setting, not a choice */
  win->s->contest = on;
  sync_contest(win);
  gen_messages(win);
  ftx_settings_save(win->s);
  if (on) {
    char t[120];
    if (ftx_msg_cq_tag_ok(win->s->contest_tag)) snprintf(t, sizeof t, "Contest mode: CQ %s · QSOs start with the grid · contest frequencies", win->s->contest_tag);
    else snprintf(t, sizeof t, "Contest mode: QSOs start with the grid · contest frequencies");
    toast(win, t);
  } else {
    toast(win, "Contest mode off");
  }
  /* the radio follows, as it does for FT8 ↔ FT4: to the band's contest
   * frequency, or back to the everyday one; the decodes of the other
   * frequency go with it */
  if (win->connected) {
    long hz = working_hz(win, ftx_band_for_hz(win->dial_hz));
    if (hz > 0 && (long)(win->dial_hz + 0.5) != hz) {
      const gboolean busy = win->transmitting || win->tuning;
      tune_radio(win, hz);                             /* refuses while transmitting */
      if (!busy) clear_decodes(win);
    }
  }
  send_status(win);
}

static void apply_decoder_params(FtxWindow *win)
{
  ftx_ft8_params p8;
  memset(&p8, 0, sizeof p8);
  p8.nQSOProgress = win->progress;
  p8.nfa = win->s->nfa; p8.nfb = win->s->nfb;
  p8.nfqso = win->s->rx_hz; p8.nftx = win->s->tx_hz;
  p8.ndepth = win->s->depth; p8.napwid = 75; p8.ncontest = 0;
  p8.lapon = win->s->ap; p8.lapcqonly = false; p8.nagain = false;
  g_strlcpy(p8.mycall, win->s->call, sizeof p8.mycall);
  g_strlcpy(p8.hiscall, win->his_call, sizeof p8.hiscall);
  g_strlcpy(p8.hisgrid, win->his_grid, sizeof p8.hisgrid);
  ftx_ft4_params p4;
  memset(&p4, 0, sizeof p4);
  p4.nQSOProgress = win->progress; p4.nfqso = win->s->rx_hz; p4.nfa = win->s->nfa; p4.nfb = win->s->nfb;
  p4.ndepth = win->s->depth; p4.ncontest = 0; p4.lapcqonly = false;
  g_strlcpy(p4.mycall, win->s->call, sizeof p4.mycall);
  g_strlcpy(p4.hiscall, win->his_call, sizeof p4.hiscall);
  ftx_rx_engine_set_ft8_params(win->eng, &p8);
  ftx_rx_engine_set_ft4_params(win->eng, &p4);
}

static void set_rx_hz(FtxWindow *win, int hz)
{
  hz = CLAMP(hz, 100, 5000);
  win->s->rx_hz = hz;
  ftx_waterfall_set_rx_hz(win->wf, hz);
  char note[24];
  snprintf(note, sizeof note, "Rx %d Hz", hz);
  ftx_decode_list_set_note(win->rxl, note);
  if (ftx_qso_panel_get_tx_eq_rx(win->qso)) {
    win->s->tx_hz = hz;
    ftx_waterfall_set_tx_hz(win->wf, hz);
    ftx_qso_panel_set_tx_hz(win->qso, hz);
  }
  apply_decoder_params(win);
  update_card(win);
}

static void set_tx_hz(FtxWindow *win, int hz)
{
  hz = CLAMP(hz, 100, 5000);
  win->s->tx_hz = hz;
  ftx_waterfall_set_tx_hz(win->wf, hz);
  ftx_qso_panel_set_tx_hz(win->qso, hz);
  apply_decoder_params(win);
  update_card(win);
}

static void set_dx(FtxWindow *win, const char *call, const char *grid)
{
  if (g_strcmp0(call ? call : "", win->his_call) != 0) {       /* another station: the reports are not this one's */
    win->rpt_rcvd[0] = '\0';
    win->rpt_sent[0] = '\0';
    ftx_qso_panel_set_received(win->qso, "");
  }
  g_strlcpy(win->his_call, call ? call : "", sizeof win->his_call);
  g_strlcpy(win->his_grid, grid ? grid : "", sizeof win->his_grid);
  ftx_qso_panel_set_dx(win->qso, win->his_call, win->his_grid);
  update_log_button(win);
  send_status(win);
  /* what we know about him: distance and bearing from the grids, the
   * country from the call prefix (cty.dat) */
  char info[200] = "";
  if (win->his_call[0]) {
    double az, km;
    FtxCtyInfo ci;
    gboolean have_cty = win->cty && ftx_cty_lookup(win->cty, win->his_call, &ci);
    if (win->his_grid[0] && ftx_grid_az_dist(win->s->grid, win->his_grid, &az, &km))
      snprintf(info, sizeof info, "%s · %.0f km · %.0f°", win->his_grid, km, az);
    else if (win->his_grid[0]) snprintf(info, sizeof info, "%s", win->his_grid);
    else if (!have_cty) snprintf(info, sizeof info, "grid unknown");
    if (have_cty) {
      size_t n = strlen(info);
      snprintf(info + n, sizeof info - n, "%s%s", n ? " · " : "", ci.country);
    }
  }
  ftx_qso_panel_set_info(win->qso, info);
  apply_decoder_params(win);
}

/* ---- the card and the clock ---------------------------------------------- */

static void update_card(FtxWindow *win)
{
  gint64 now = g_get_real_time();
  double p = period_s(win);
  double secs = (now / 1000000) % 86400 + (now % 1000000) / 1e6;
  double into = fmod(secs, p);
  gboolean odd = ((gint64)floor(secs / p)) % 2 == 1;
  gboolean ours_now = (odd != win->tx_first);     /* tx_first = we transmit in the even period */
  int start = (int)(floor(secs / p) * p);
  char state[224], detail[48];
  const char *msg = win->msgs.tx[win->ntx - 1];
  FtxTxBadge badge = FTX_TX_BADGE_RX;
  const gboolean autoseq = ftx_qso_panel_get_auto_seq(win->qso);
  if (!win->s->call[0]) {
    snprintf(state, sizeof state, "Set your callsign and grid in Preferences › Station");
    msg = "";
    detail[0] = '\0';
  } else if (win->tuning) {
    snprintf(state, sizeof state, "Tune · steady tone on the air");
    msg = "TUNE";
    snprintf(detail, sizeof detail, "%d Hz", win->s->tx_hz);
    badge = FTX_TX_BADGE_TUNE;
  } else if (win->transmitting) {
    snprintf(state, sizeof state, "Transmitting · %s period %02d%02d%02d · %.0f s left%s", odd ? "odd" : "even",
             start / 3600, (start / 60) % 60, start % 60, p - into, autoseq ? " · auto sequence" : "");
    msg = win->tx_msg_now;
    snprintf(detail, sizeof detail, "Tx%d · %d Hz", win->tx_ntx_now, win->s->tx_hz);
    badge = FTX_TX_BADGE_ON_AIR;
  } else if (win->tx_enabled) {
    double wait = ours_now ? (p - into) + p : (p - into);
    snprintf(state, sizeof state, "TX enabled · goes out in the %s period · %.0f s%s", win->tx_first ? "even" : "odd", wait,
             autoseq ? " · auto sequence" : "");
    snprintf(detail, sizeof detail, "Tx%d · %d Hz", win->ntx, win->s->tx_hz);
    badge = FTX_TX_BADGE_ARMED;
  } else {
    snprintf(state, sizeof state, "%s%s%s · %s period %02d%02d%02d · %.0f s left · our slot%s", win->tx_note, win->tx_note[0] ? " · " : "",
             win->connected ? "Receiving" : "Not connected",
             odd ? "odd" : "even", start / 3600, (start / 60) % 60, start % 60, p - into, ours_now ? "" : " next");
    snprintf(detail, sizeof detail, "Tx%d · %d Hz", win->ntx, win->s->tx_hz);
  }
  ftx_qso_panel_set_card(win->qso, state, msg[0] ? msg : "(no message)", detail, badge);
}

/* m_txFirst with its check box: the period we transmit in (TRUE = even) */
static void set_tx_first(FtxWindow *win, gboolean even)
{
  even = even != FALSE;
  if (win->tx_first == even && ftx_qso_panel_get_tx_first(win->qso) == even) return;
  win->tx_first = even;
  win->s->tx_first = even;
  ftx_qso_panel_set_tx_first(win->qso, even);
  update_card(win);
}

/* ---- the period line under the waterfall --------------------------------- */

/* Fills over the period; red while we are on the air or in our slot with TX
 * enabled, green while receiving.  Drawn by the program, so it survives any
 * GTK theme.  The shades are the passband fills of sdr-for-linux (the
 * waterfall's COL_RX_FILL / COL_TX_FILL), toned down — Richard 2026-10-11:
 * "stejný odstín zelené a rudé ... moc svítí". */
static void draw_period_line(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer user)
{
  (void)a;
  FtxWindow *win = user;
  cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
  cairo_rectangle(cr, 0, 0, w, h);
  cairo_fill(cr);
  if (win->line_tx) cairo_set_source_rgba(cr, 1.00, 0.28, 0.22, 0.55);
  else cairo_set_source_rgba(cr, 0.16, 0.66, 0.36, 0.65);
  cairo_rectangle(cr, 0, 0, w * win->line_frac, h);
  cairo_fill(cr);
}

/* ---- transmitting ---------------------------------------------------------- */

static gboolean mode_ok(FtxWindow *win)
{
  if (!win->s->check_mode) return TRUE;
  char *m = g_ascii_strdown(ftx_rx_engine_mode(win->eng), -1);
  gboolean ok = strcmp(m, "digu") == 0 || strcmp(m, "usb") == 0;
  if (!ok) {
    char t[96];
    snprintf(t, sizeof t, "The radio is in %s — switch it to DIGU before transmitting", m[0] ? m : "an unknown mode");
    toast(win, t);
  }
  g_free(m);
  return ok;
}

static void disable_tx(FtxWindow *win)
{
  win->tx_enabled = FALSE;
  ftx_qso_panel_set_tx_enabled(win->qso, FALSE);
  update_card(win);
}

/* the operator starts over: the watchdog and the repeat limits count from here */
static void rearm(FtxWindow *win)
{
  win->watchdog_count = 0;
  win->rep_count = 0;
  win->tx_note[0] = '\0';
}

/* TX switched itself off: say why, on the console until the operator acts */
static void give_up(FtxWindow *win, const char *why)
{
  g_strlcpy(win->tx_note, why, sizeof win->tx_note);
  toast(win, why);
  win->watchdog_count = 0;
  win->rep_count = 0;
  disable_tx(win);
}

/* auto_tx_mode (true): Enable TX switched on by the program */
static void enable_tx(FtxWindow *win)
{
  rearm(win);
  if (win->tx_enabled || !win->connected || win->tuning) return;
  win->tx_enabled = TRUE;
  ftx_qso_panel_set_tx_enabled(win->qso, TRUE);
  win->tx_period_idx = -1;
  update_card(win);
  send_status(win);
}

static void write_all_txt_tx(FtxWindow *win, const char *msg)
{
  if (!win->s->all_txt) return;
  if (!win->all_txt) {
    char *path = g_build_filename(ftx_settings_data_dir(), "ALL.TXT", NULL);
    win->all_txt = fopen(path, "a");
    g_free(path);
    if (!win->all_txt) return;
  }
  GDateTime *now = g_date_time_new_now_utc();
  char *ts = g_date_time_format(now, "%y%m%d_%H%M%S");
  char mhz[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(mhz, sizeof mhz, "%10.3f", win->dial_hz / 1e6);
  fprintf(win->all_txt, "%s%s Tx %-6s   0  0.0%5d %s\n", ts, mhz, win->s->ft4 ? "FT4" : "FT8", win->s->tx_hz, msg);
  fflush(win->all_txt);
  g_free(ts);
  g_date_time_unref(now);
}

/* start the current message in this period (guiUpdate: m_bTxTime, fTR < 0.75) */
static void start_transmission(FtxWindow *win, gint64 period_start_us)
{
  const char *msg = win->msgs.tx[win->ntx - 1];
  if (!mode_ok(win)) { disable_tx(win); return; }
  /* runaway watchdog: the same message over and over */
  if (strcmp(msg, win->watchdog_msg) == 0) win->watchdog_count++;
  else { win->watchdog_count = 1; g_strlcpy(win->watchdog_msg, msg, sizeof win->watchdog_msg); }
  if (win->s->watchdog_min > 0 && win->watchdog_count * 2 * period_s(win) > win->s->watchdog_min * 60.0) {
    give_up(win, "TX off: the watchdog — the same message for too long");
    return;
  }
  /* the limits of Preferences › Station: the CQ, or the same step of the QSO
   * with the same station, sent that many times with nothing coming back
   * (the step, not the text: his report may change while he repeats himself) */
  {
    const gboolean cq = win->ntx == 6;
    const char *key = cq ? "" : win->his_call;
    if (win->rep_ntx == win->ntx && strcmp(win->rep_call, key) == 0) win->rep_count++;
    else { win->rep_count = 1; win->rep_ntx = win->ntx; g_strlcpy(win->rep_call, key, sizeof win->rep_call); }
    const int limit = cq ? win->s->max_cq : win->s->max_repeats;
    if (limit > 0 && win->rep_count > limit) {
      char why[96];
      if (cq) snprintf(why, sizeof why, "TX off: no answer to %d CQ%s", limit, limit == 1 ? "" : "s");
      else snprintf(why, sizeof why, "TX off: %s did not answer %d call%s", key[0] ? key : "the station", limit, limit == 1 ? "" : "s");
      give_up(win, why);
      return;
    }
  }
  gint64 start = period_start_us + (gint64)((win->s->ft4 ? FTX_TX_DELAY_FT4 : FTX_TX_DELAY_FT8) * 1e6);
  char sent[38];
  if (!ftx_tx_engine_transmit(win->tx, ftx_rx_engine_tci(win->eng), win->s->ft4, msg, win->s->tx_hz, start,
                              win->s->tx_level_pct / 100.0, sent)) {
    toast(win, "The message does not pack — not transmitted");
    disable_tx(win);
    return;
  }
  g_strlcpy(win->tx_msg_now, sent, sizeof win->tx_msg_now);
  win->tx_ntx_now = win->ntx;
  /* m_dateTimeQSOOn: the first message to him starts the QSO clock, backdated
   * by the steps we skipped (now - (ntx-1)·TRperiod - seconds into the period) */
  if (win->ntx != 6 && win->his_call[0] &&
      (strcmp(win->qso_call, win->his_call) != 0 || (win->qso_logged && win->ntx <= 2))) {
    g_strlcpy(win->qso_call, win->his_call, sizeof win->qso_call);
    win->qso_on_us = period_start_us - (gint64)((win->ntx - 1) * period_s(win) * 1e6);
    win->qso_logged = FALSE;
    win->rr73_owes_73 = FALSE;
    win->rpt_sent[0] = '\0';
  }
  /* m_rptSent (mainwindow.cpp ~8153): the report is what went out in
   * "HISCALL MYCALL -05" or "R-05", not the console value, which keeps
   * following his signal within the QSO */
  {
    char **w = g_strsplit(sent, " ", 4);
    if (w[0] && w[1] && w[2]) {
      const char *r = w[2][0] == 'R' && (w[2][1] == '-' || w[2][1] == '+') ? w[2] + 1 : w[2];
      char *end; long v = strtol(r, &end, 10);
      if (r[0] && *end == '\0' && v >= -50 && v < 50) g_strlcpy(win->rpt_sent, r, sizeof win->rpt_sent);
    }
    g_strfreev(w);
  }
  send_status(win);
  /* the Rx-frequency pane shows our transmission as a Tx line, like WSJT-X */
  FtxDecodeRow row;
  memset(&row, 0, sizeof row);
  gint64 secs = (period_start_us / 1000000) % 86400;
  row.nutc = (int)((secs / 3600) * 10000 + ((secs / 60) % 60) * 100 + secs % 60);
  row.freq = win->s->tx_hz;
  g_strlcpy(row.msg, sent, sizeof row.msg);
  row.kind = FTX_DECODE_TX;
  row.ft4 = win->s->ft4;
  ftx_decode_list_add(win->rxl, &row);
  write_all_txt_tx(win, sent);
}

static void maybe_transmit(FtxWindow *win)
{
  if (!win->tx_enabled || !win->connected || win->tuning || ftx_tx_engine_active(win->tx)) return;
  const gint64 now = g_get_real_time();
  const gint64 period_us = (gint64)(period_s(win) * 1e6);
  const gint64 pidx = now / period_us;              /* the epoch is period-aligned */
  const gboolean odd = (pidx % 2) == 1;
  if (odd == win->tx_first) return;                 /* not our period */
  if (pidx == win->tx_period_idx) return;           /* already handled this period */
  if (now - pidx * period_us >= (gint64)(0.75 * period_us)) return;   /* too late to start */
  if (!win->msgs.tx[win->ntx - 1][0]) return;
  win->tx_period_idx = pidx;
  start_transmission(win, pidx * period_us);
}

/* message_is_73 for standard messages: the last word is 73 or RR73 */
static gboolean message_is_73(const char *msg)
{
  const char *sp = strrchr(msg, ' ');
  const char *last = sp ? sp + 1 : msg;
  return strcmp(last, "73") == 0 || strcmp(last, "RR73") == 0;
}

static void on_tx_state(gboolean transmitting, const char *info, gpointer user)
{
  FtxWindow *win = user;
  if (transmitting) {
    if (!win->tuning) {
      win->transmitting = TRUE;
      ftx_qso_panel_set_on_air(win->qso, win->tx_ntx_now - 1);
    }
  } else {
    gboolean was_tune = win->tuning;
    win->transmitting = FALSE;
    win->tuning = FALSE;
    ftx_qso_panel_set_on_air(win->qso, -1);
    if (was_tune) {
      ftx_qso_panel_set_tune(win->qso, FALSE);
    } else if (strcmp(info, "done") == 0) {
      /* after a transmission (mainwindow.cpp ~8106): the first 73 ends the QSO and auto TX */
      gboolean is_73 = message_is_73(win->tx_msg_now);
      gboolean sent_first_73 = is_73 && !message_is_73(win->last_sent);
      if (sent_first_73 || (is_73 && win->progress == CALLING)) {
        disable_tx(win);
        toast(win, "73 sent — QSO complete, TX off");
      }
      if (is_73 && win->progress != CALLING && win->s->auto_log && !win->qso_logged && win->his_call[0]) log_qso(win, TRUE);
      if (is_73) win->rr73_owes_73 = FALSE;
      g_strlcpy(win->last_sent, win->tx_msg_now, sizeof win->last_sent);
    }
  }
  update_card(win);
  send_status(win);
}

static void on_tune(FtxWindow *win, gboolean on)
{
  if (on) {
    if (!win->connected || ftx_tx_engine_active(win->tx) || !mode_ok(win)) { ftx_qso_panel_set_tune(win->qso, FALSE); return; }
    win->tuning = TRUE;
    if (!ftx_tx_engine_tune(win->tx, ftx_rx_engine_tci(win->eng), win->s->tx_hz, win->s->tx_level_pct / 100.0)) {
      win->tuning = FALSE;
      ftx_qso_panel_set_tune(win->qso, FALSE);
    }
  } else if (win->tuning) {
    ftx_tx_engine_stop(win->tx);
  }
  update_card(win);
}

static void halt_tx(FtxWindow *win)
{
  ftx_tx_engine_stop(win->tx);
  win->tuning = FALSE;
  ftx_qso_panel_set_tune(win->qso, FALSE);
  win->tx_note[0] = '\0';
  disable_tx(win);
}

/* Esc = Halt TX anywhere in the window (Richard 2026-10-11: "halt tx tlačítko
 * musí reagovat na ESC klávesu").  Bubble phase, so a dialog or popover that
 * is open takes the Esc for itself first and closes. */
static gboolean on_key(GtkEventControllerKey *c, guint keyval, guint keycode, GdkModifierType state, gpointer user)
{
  (void)c; (void)keycode; (void)state;
  FtxWindow *win = user;
  if (keyval != GDK_KEY_Escape) return FALSE;
  gboolean was_active = win->tx_enabled || win->transmitting || win->tuning;
  halt_tx(win);
  if (was_active) toast(win, "Halt TX");
  return TRUE;
}

static gboolean tick(gpointer data)
{
  FtxWindow *win = data;
  gint64 now = g_get_real_time();
  gint64 s = (now / 1000000) % 86400;
  double p = period_s(win);
  double secs = s + (now % 1000000) / 1e6;
  double into = fmod(secs, p);
  gboolean odd = ((gint64)floor(secs / p)) % 2 == 1;
  ftx_status_bar_set_clock(win->sb, (int)(s / 3600), (int)((s / 60) % 60), (int)(s % 60));
  const gboolean ours_now = (odd != win->tx_first);
  win->line_frac = into / p;
  win->line_tx = win->transmitting || win->tuning || (win->tx_enabled && ours_now);
  gtk_widget_queue_draw(win->line);
  maybe_transmit(win);
  static int last_sec = -1;
  if ((int)s != last_sec) { last_sec = (int)s; update_card(win); }
  return G_SOURCE_CONTINUE;
}

/* ---- messages ------------------------------------------------------------- */

static void gen_messages(FtxWindow *win)
{
  ftx_msg_gen_std(&win->msgs, win->pc, win->s->call, win->s->grid, win->his_call,
                  ftx_qso_panel_get_report(win->qso), win->s->rr73, win->s->contest ? win->s->contest_tag : NULL);
  for (int i = 0; i < 6; i++) ftx_qso_panel_set_message(win->qso, i, win->msgs.tx[i], win->msgs.valid[i]);
  update_card(win);
}

static void set_ntx(FtxWindow *win, int n)
{
  win->ntx = CLAMP(n, 1, 6);
  ftx_qso_panel_set_next(win->qso, win->ntx - 1);
  update_card(win);
}

/* Contest mode with "No 73 after RR73": his RR73 to our R-report completes
 * the QSO — both sides have the callsigns, the exchange and a QSL (FT
 * Challenge rule 7.18: "A third QSL (e.g., 73) is not necessary").  It is
 * logged here instead of after our 73 and TX switches off; Tx5 stays
 * selected, so Enable TX would still send the 73.  (WSJT-X 3.0.2 carries
 * this branch for its contest modes switched off: "Always Send 73 after
 * receiving RRR or RR73, even in contest mode".) */
static void contest_qso_done(FtxWindow *win)
{
  g_strlcpy(win->tx_note, "QSO complete", sizeof win->tx_note);
  win->watchdog_count = 0;
  win->rep_count = 0;
  /* a weak RR73 can decode in the last stage, when our slot has begun and the
   * R-report is on its way out once more: nothing is left to say */
  if (!win->tuning && ftx_tx_engine_active(win->tx)) ftx_tx_engine_stop(win->tx);
  disable_tx(win);
  if (win->s->auto_log && !win->qso_logged && win->his_call[0]) log_qso(win, TRUE);
  toast(win, "RR73 received — QSO complete, TX off");
  send_status(win);
}

/* MainWindow::processMessage for FT8/FT4, SpecOp::NONE, no VHF features.
 * double_clicked: the operator picked the message (m_bDoubleClicked);
 * otherwise the auto-sequencer reacts to a message for us. */
static void process_message(FtxWindow *win, const FtxDecodeRow *d, gboolean double_clicked, gboolean shift, gboolean ctrl)
{
  char mybase[16], w1[16], w2[16], w3[16], w4[16];
  ftx_msg_base_call(win->s->call, mybase, sizeof mybase);
  if (!mybase[0]) { toast(win, "Set your callsign in Preferences › Station first"); return; }
  const int freq = d->freq;

  if (d->kind == FTX_DECODE_TX) {                 /* our own transmission in the Rx pane */
    if (!shift) set_rx_hz(win, freq);
    if ((ctrl || shift) && !ftx_qso_panel_get_hold(win->qso)) set_tx_hz(win, freq);
    return;
  }

  gboolean tokens_ok = ftx_msg_tokens(d->msg, w1, w2, w3, w4);
  char clean[64];
  {
    gsize j = 0;
    for (const char *p = d->msg; *p && j + 1 < sizeof clean; p++) if (*p != '<' && *p != '>') clean[j++] = *p;
    clean[j] = '\0';
  }
  gboolean is_73 = FALSE;
  {
    char **ws = g_strsplit(clean, " ", -1);
    for (char **p = ws; *p; p++) if (strcmp(*p, "73") == 0 || strcmp(*p, "RR73") == 0) is_73 = TRUE;
    g_strfreev(ws);
  }
  gboolean is_standard = ftx_msg_is_standard(win->pc, d->msg);
  if (!is_73 && !is_standard && !strchr(d->msg, '<')) return;

  /* which period he transmits in → we take the other one */
  int nmod = (int)fmod((double)((d->nutc / 10000) * 3600 + ((d->nutc / 100) % 100) * 60 + d->nutc % 100), 2.0 * period_s(win));
  set_tx_first(win, nmod != 0);

  if (!tokens_ok || !w1[0] || !w2[0]) return;

  char hiscall[16], hisgrid[8];
  ftx_msg_de_call_and_grid(d->msg, hiscall, hisgrid);
  if (double_clicked && strcmp(hiscall, mybase) == 0) return;             /* no QSO with yourself */
  {
    char pat_me[24], pat_his[24];
    snprintf(pat_me, sizeof pat_me, " %s ", mybase);
    snprintf(pat_his, sizeof pat_his, " %s ", hiscall);
    char padded[72];
    snprintf(padded, sizeof padded, " %s ", clean);
    if (double_clicked && strstr(padded, pat_me) && strstr(padded, pat_his) && strstr(padded, " 73")) return;   /* the final 73 of our QSO */
  }
  {
    char t[24];
    snprintf(t, sizeof t, "%s/R", hiscall);
    if (strstr(clean, t)) g_strlcpy(hiscall, t, sizeof hiscall);
    snprintf(t, sizeof t, "%s/P", hiscall);
    if (strstr(clean, t)) g_strlcpy(hiscall, t, sizeof hiscall);
  }

  char firstcall[16];
  g_strlcpy(firstcall, w1, sizeof firstcall);
  if (strncmp(firstcall, "CQ ", 3) == 0) g_strlcpy(firstcall, "CQ", sizeof firstcall);

  /* Tx frequency follows a CQ or a station in QSO with someone else, unless held */
  if ((ftx_msg_is_callsign(firstcall) && strcmp(firstcall, win->s->call) != 0 && strcmp(firstcall, mybase) != 0 &&
       strcmp(firstcall, "DE") != 0) || strcmp(firstcall, "CQ") == 0 || strcmp(firstcall, "QRZ") == 0 || ctrl || shift) {
    if (!ftx_qso_panel_get_hold(win->qso) || shift || ctrl) set_tx_hz(win, freq);
  }

  char partner_base[16], base_call[16];
  ftx_msg_base_call(ftx_qso_panel_get_dx_call(win->qso), partner_base, sizeof partner_base);
  ftx_msg_base_call(hiscall, base_call, sizeof base_call);

  char dtext[80], pat1[24], pat2[24], pat3[24];
  snprintf(dtext, sizeof dtext, " %s ", clean);
  snprintf(pat1, sizeof pat1, " %s ", mybase);
  snprintf(pat2, sizeof pat2, "/%s ", mybase);
  snprintf(pat3, sizeof pat3, " %s/", mybase);
  const gboolean for_us = strstr(dtext, pat1) || strstr(dtext, pat2) || strstr(dtext, pat3) || strcmp(firstcall, "DE") == 0;
  const gboolean tx1 = win->s->contest || !win->s->skip_tx1;      /* a contest QSO always starts with the grid */
  const int first = tx1 ? 1 : 2, first_progress = tx1 ? REPLYING : REPORT;
  gboolean contest_done = FALSE;

  if (for_us) {
    char *end;
    long n3 = strtol(w3, &end, 10);
    gboolean w3_num = w3[0] && *end == '\0';
    if ((strstr(w1, mybase) || strcmp(w1, "DE") == 0) &&
        (strstr(w2, partner_base) != NULL || double_clicked || win->progress == CALLING)) {
      /* Contest mode, "My report before RR73" (not WSJT-X): he rogers what he
       * has of us before any report of ours went out to him — "R-23" straight
       * after our call, or "R KN10" from a station in a grid-only contest
       * mode.  WSJT-X answers RR73, and the QSO is over without our SNR (the
       * FT Challenge exchange is grid and SNR, rule 7.17).  Here our R-report
       * (Tx3) goes out first and his RR73 completes the QSO, in the same
       * number of transmissions.  Tried once: when he only repeats himself,
       * the roger goes out as WSJT-X would have sent it. */
      const gboolean he_rogers = (strcmp(w3, "R") == 0 && ftx_msg_is_grid(w4)) || (w3[0] == 'R' && (w3[1] == '-' || w3[1] == '+'));
      const gboolean report_out = win->rpt_sent[0] && partner_base[0] && strcmp(partner_base, base_call) == 0;
      const gboolean rpt_first = win->s->contest && win->s->contest_rpt_first && he_rogers;
      if (rpt_first && !report_out) {
        set_ntx(win, 3);
        win->progress = ROGER_REPORT;
      } else if (rpt_first && win->progress == ROGER_REPORT) {
        set_ntx(win, 4);
        win->progress = ROGERS;
      } else if (ftx_msg_is_grid(w3)) {
        set_ntx(win, 2);
        win->progress = REPORT;
      } else if (strcmp(w3, "RRR") == 0 || (w3_num && n3 == 73 && win->progress == ROGERS) || strcmp(w3, "RR73") == 0 ||
                 (strcmp(w3, "R") == 0 && win->progress != REPORT)) {
        if (w3[0] == 'R' && strncmp(w3, "RR73", 4) != 0 && strncmp(w3, "RR", 2) != 0 && win->progress != ROGER_REPORT) {
          set_ntx(win, 4);
        } else if ((win->progress > CALLING && win->progress < ROGERS) || strcmp(w3, "RRR") == 0 || strcmp(w3, "RR73") == 0) {
          set_ntx(win, 5);
          /* contest mode: the partner's RR73 answering the R-report we sent */
          if (win->s->contest && win->s->contest_no73 && strcmp(w3, "RR73") == 0 && win->progress == ROGER_REPORT &&
              partner_base[0] && strstr(w2, partner_base) != NULL &&
              win->tx_ntx_now == 3 && strcmp(win->qso_call, win->his_call) == 0) contest_done = TRUE;
        } else if (win->progress == ROGERS) {
          set_ntx(win, 6);
          toast(win, "QSO complete");
        } else {
          set_ntx(win, first);
          win->progress = first_progress;
        }
        if (win->progress >= ROGER_REPORT) win->progress = SIGNOFF;
      } else if (win->progress >= REPLYING && w3[0] == 'R') {
        set_ntx(win, 4);
        win->progress = ROGERS;
      } else if (win->progress >= CALLING) {
        if (w3_num && n3 >= -50 && n3 <= 49) {
          if (strncmp(w3, "R-", 2) == 0 || strncmp(w3, "R+", 2) == 0) { set_ntx(win, 4); win->progress = ROGERS; }
          else { set_ntx(win, 3); win->progress = ROGER_REPORT; }
        } else if (w3[0] == 'R' && (w3[1] == '-' || w3[1] == '+')) {
          set_ntx(win, 4);
          win->progress = ROGERS;
        }
      } else {
        return;
      }
    } else if (win->progress >= ROGERS && strstr(w1, mybase) && strcmp(w2, "73") == 0) {
      set_ntx(win, 5);
      win->progress = SIGNOFF;
    } else if (!is_73) {
      set_ntx(win, 2);
      win->progress = REPORT;
    } else {
      return;
    }
  } else if (strcmp(firstcall, "DE") == 0 && strcmp(w3, "73") == 0) {
    set_ntx(win, first);
    win->progress = first_progress;
  } else if (is_73 && !is_standard) {
    set_ntx(win, 5);
    win->progress = SIGNOFF;
  } else {
    set_ntx(win, first);                        /* just work them */
    win->progress = first_progress;
  }

  /* we are reacting to the message */
  win->calling_cq = FALSE;
  if (!shift) set_rx_hz(win, freq);
  if (ftx_msg_is_callsign(hiscall) && (strcmp(base_call, partner_base) != 0 || strcmp(base_call, hiscall) != 0)) {
    const char *grid = strcmp(partner_base, base_call) != 0 ? "" : win->his_grid;
    set_dx(win, hiscall, grid);
  }
  if (ftx_msg_is_grid(hisgrid)) {
    char g4[8];
    g_strlcpy(g4, hisgrid, sizeof g4);
    g4[4] = '\0';
    if (strncmp(win->his_grid, g4, 4) != 0) set_dx(win, win->his_call, g4);
  }
  /* a message without a locator — he answers with a report, or we return to
   * him after calling someone else: the locator he last sent in a CQ or a
   * call (heard.h).  WSJT-X leaves the DX Grid empty here unless CALL3.TXT
   * has the call, and the QSO goes into the log without one. */
  if (!win->his_grid[0] && win->his_call[0]) {
    const char *heard = ftx_heard_grid(win->heard, win->his_call);
    if (heard) {
      char call[16], g4[8];
      g_strlcpy(call, win->his_call, sizeof call);
      g_strlcpy(g4, heard, sizeof g4);
      set_dx(win, call, g4);
    }
  }
  /* m_rptRcvd: a report in his message to us, whether we double-clicked or the
   * sequencer took it; a message without one leaves the last report alone */
  {
    char dxbase[16], rpt[8];
    ftx_msg_base_call(win->his_call, dxbase, sizeof dxbase);
    if (ftx_msg_report_in(win->pc, d->msg, mybase, dxbase, rpt)) {
      g_strlcpy(win->rpt_rcvd, rpt, sizeof win->rpt_rcvd);
      ftx_qso_panel_set_received(win->qso, win->rpt_rcvd);
    }
  }
  /* the report to send is his SNR; FT8/FT4 update it within the QSO too */
  int n = CLAMP(d->snr, -50, 49);
  ftx_qso_panel_set_report(win->qso, n);
  gen_messages(win);
  apply_decoder_params(win);
  if (contest_done) {
    win->rr73_owes_73 = TRUE;
    win->rr73_nutc = d->nutc;
    contest_qso_done(win);
    return;
  }
  /* quick_call ("Double-click on call sets Tx enable"): the call goes out in our next period */
  if (double_clicked) {
    rearm(win);
    if (win->s->dclick_tx) enable_tx(win);
    else update_card(win);
  }
}

/* ---- engine callbacks (main context) --------------------------------------- */

static void write_all_txt(FtxWindow *win, const FtxRxDecode *d)
{
  if (!win->s->all_txt) return;
  if (!win->all_txt) {
    char *path = g_build_filename(ftx_settings_data_dir(), "ALL.TXT", NULL);
    win->all_txt = fopen(path, "a");
    g_free(path);
    if (!win->all_txt) return;
  }
  char dts[G_ASCII_DTOSTR_BUF_SIZE], mhz[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(dts, sizeof dts, "%4.1f", d->dt);
  g_ascii_formatd(mhz, sizeof mhz, "%10.3f", win->dial_hz / 1e6);
  char d37[38], annot[8] = "";
  snprintf(d37, sizeof d37, "%-37.37s", d->msg);
  if (d->nap != 0) {
    snprintf(annot, sizeof annot, " a%d", d->nap % 10);
    if (d->qual < 0.17f) d37[36] = '?';
  }
  g_strchomp(d37);
  fprintf(win->all_txt, "%06d_%06d%s Rx %-6s %3d %s %4d %s%s\n", d->day, d->nutc, mhz, d->ft4 ? "FT4" : "FT8", d->snr, dts, (int)(d->freq + 0.5f), d37, annot);
}

static void on_decode(const FtxRxDecode *d, gpointer user)
{
  FtxWindow *win = user;
  char mybase[16], w1[16], w2[16], w3[16], w4[16];
  ftx_msg_base_call(win->s->call, mybase, sizeof mybase);
  ftx_msg_tokens(d->msg, w1, w2, w3, w4);
  /* jt9's "?": an a-priori decode of low quality.  It is shown like any
   * other, but nothing is taken from it without the operator. */
  const gboolean low = d->nap != 0 && d->qual < 0.17f;
  /* his locator, should a QSO with him begin or resume with a message that
   * carries none */
  if (!low) ftx_heard_note(win->heard, d->msg);

  /* for_us: the first word is my call (the Rx-pane rule of readFromStdout) */
  char first[16] = "";
  {
    char clean[64];
    gsize j = 0;
    for (const char *p = d->msg; *p && j + 1 < sizeof clean; p++) if (*p != '<' && *p != '>') clean[j++] = *p;
    clean[j] = '\0';
    const char *sp = strchr(clean, ' ');
    g_strlcpy(first, clean, sizeof first);
    if (sp && (gsize)(sp - clean) < sizeof first) first[sp - clean] = '\0';
  }
  gboolean for_us = mybase[0] && (strstr(first, mybase) != NULL ||
                                  (strcmp(first, "DE") == 0 && abs((int)d->freq - win->s->rx_hz) <= 10));
  if (mybase[0]) {
    if (strcmp(mybase, win->s->call) == 0) { if (strcmp(mybase, first) != 0) for_us = FALSE; }
    else if (strcmp(win->s->call, first) != 0) for_us = FALSE;
  }
  gboolean is_cq = strncmp(d->msg, "CQ ", 3) == 0 || strncmp(d->msg, "QRZ ", 4) == 0;
  gboolean right = for_us || abs((int)d->freq - win->s->rx_hz) <= 10;
  if (!right && mybase[0] && win->his_call[0]) {
    char pat[40];
    snprintf(pat, sizeof pat, "%s %s", mybase, win->his_call);
    char clean[64];
    gsize j = 0;
    for (const char *p = d->msg; *p && j + 1 < sizeof clean; p++) if (*p != '<' && *p != '>') clean[j++] = *p;
    clean[j] = '\0';
    if (strstr(clean, pat)) right = TRUE;
  }

  FtxDecodeRow row;
  memset(&row, 0, sizeof row);
  row.nutc = d->nutc; row.snr = d->snr; row.dt = d->dt; row.freq = (int)(d->freq + 0.5f);
  g_strlcpy(row.msg, d->msg, sizeof row.msg);
  row.ft4 = d->ft4;
  row.nap = d->nap;
  row.qual = d->qual;
  /* the DE station's country after the message (displaytext.cpp: CQ calls
   * with "Show DXCC…", every message with "Show DXCC for all messages") */
  if (win->cty && w2[0] && (win->s->country == 2 || (win->s->country == 1 && is_cq))) {
    FtxCtyInfo ci;
    if (ftx_cty_lookup(win->cty, w2, &ci)) ftx_msg_country_short(ci.country, row.country, sizeof row.country);
  }
  const gboolean b4 = w2[0] && g_hash_table_contains(win->b4, w2);
  g_strlcpy(row.de, w2, sizeof row.de);
  row.new_dxcc = win->s->tag_dxcc && w2[0] && g_hash_table_contains(win->newdx, w2);
  row.kind = for_us ? FTX_DECODE_TO_ME : (b4 && win->s->dim_b4) ? FTX_DECODE_B4 : (is_cq && win->s->hl_cq) ? FTX_DECODE_CQ : FTX_DECODE_PLAIN;
  ftx_decode_list_add(win->band, &row);
  if (win->udp && ftx_wsjtx_udp_running(win->udp)) {
    /* Decode (type 2): the period's UTC time, the jt9 mode letter, "?" decodes as low confidence */
    const guint32 ms = (guint32)(((d->nutc / 10000) * 3600 + ((d->nutc / 100) % 100) * 60 + d->nutc % 100) * 1000);
    ftx_wsjtx_udp_decode(win->udp, TRUE, ms, d->snr, d->dt, (guint32)(d->freq + 0.5f), d->ft4 ? "+" : "~", d->msg, low, FALSE);
  }
  if (right) ftx_decode_list_add(win->rxl, &row);

  if (w2[0]) {
    char label[24];
    g_strlcpy(label, w2, sizeof label);     /* green already says CQ (Richard 2026-10-11) */
    if (low) g_strlcat(label, "?", sizeof label);
    ftx_waterfall_add_label(win->wf, d->nutc, d->freq, label,
                            for_us ? FTX_WF_LABEL_TO_ME : is_cq ? FTX_WF_LABEL_CQ : FTX_WF_LABEL_PLAIN);
  }
  write_all_txt(win, d);
  psk_post(win, d);

  /* the auto-sequencer reacts when our partner calls us (auto_sequence in
   * mainwindow.cpp: TX enabled and Auto sequence on).  Not to a "?" decode,
   * unlike WSJT-X, whose auto_sequence takes every decode: of the twelve
   * addressed to OK1BR in five days on the air none was genuine, and one
   * moved a QSO a step on and put a report into the log that was never sent
   * (JA9LX, 2026-12-06).  A double-click on the line still uses it. */
  if (win->tx_enabled && ftx_qso_panel_get_auto_seq(win->qso) && for_us && mybase[0]) {
    char partner_base[16];
    ftx_msg_base_call(win->his_call, partner_base, sizeof partner_base);
    gboolean from_partner = partner_base[0] && strstr(w2, partner_base) != NULL;
    if (from_partner || win->calling_cq) {
      if (!low) process_message(win, &row, FALSE, FALSE, FALSE);
      else {
        char t[96];
        snprintf(t, sizeof t, "Uncertain decode (?) from %s not used — double-click the line to use it", w2[0] ? w2 : "the station");
        toast(win, t);
      }
    }
  }

  /* Contest mode, after "No 73 after RR73" closed and logged the QSO: a
   * station whose program waits for a 73 keeps sending RR73 — four of the
   * forty-one that sent RR73 in the FT Challenge 2026 did, two to six times,
   * until the operator sent a 73 by hand.  His first repeat gets one 73; TX
   * switches off after it as after any 73, and a further repeat gets none. */
  if (win->rr73_owes_73 && !win->tx_enabled && !low && for_us && mybase[0] && d->nutc != win->rr73_nutc &&
      win->s->contest && win->s->contest_no73 && ftx_qso_panel_get_auto_seq(win->qso) &&
      win->qso_logged && win->ntx == 5 && win->his_call[0] && strcmp(win->qso_call, win->his_call) == 0 &&
      strcmp(w3, "RR73") == 0) {
    char partner_base[16];
    ftx_msg_base_call(win->his_call, partner_base, sizeof partner_base);
    if (partner_base[0] && strstr(w2, partner_base) != NULL) {
      char t[96];
      win->rr73_owes_73 = FALSE;
      enable_tx(win);
      snprintf(t, sizeof t, "RR73 again from %s — sending 73", win->his_call);
      toast(win, t);
    }
  }
}

static void on_period(const FtxRxPeriod *p, gpointer user)
{
  FtxWindow *win = user;
  /* Status once per period as WSJT-X does around each decode cycle: a logger
   * started after us learns our dial and mode (its Decode verdicts need both) */
  send_status(win);
  char buf[96];
  switch (p->status) {
  case FTX_RX_PERIOD_GAP:
    snprintf(buf, sizeof buf, "%06d skipped · %d ms without audio", p->nutc, p->gap_ms);
    break;
  case FTX_RX_PERIOD_KEYED:
    snprintf(buf, sizeof buf, "%06d skipped · radio keyed", p->nutc);
    break;
  default:
    snprintf(buf, sizeof buf, "%d decode%s · %.1f s · peak %.0f %% FS", p->ndecodes, p->ndecodes == 1 ? "" : "s",
             p->decode_ms / 1000.0, 100.0 * p->peak / 32767.0);
    ftx_status_bar_set_clock_health(win->sb, win->s->show_dt_health, p->have_dt, p->mean_dt, win->s->clock_warn_dt);
    break;
  }
  ftx_status_bar_set_decodes(win->sb, buf);
  {
    char note[40];
    if (p->status == FTX_RX_PERIOD_DECODED) snprintf(note, sizeof note, "%d decode%s · %06d", p->ndecodes, p->ndecodes == 1 ? "" : "s", p->nutc);
    else snprintf(note, sizeof note, "%06d skipped", p->nutc);
    ftx_decode_list_set_note(win->band, note);
  }
  if (win->all_txt) fflush(win->all_txt);
  ftx_decode_list_prune(win->band, win->s->keep_periods);
  ftx_decode_list_prune(win->rxl, win->s->keep_periods);
  win->last_nutc = p->nutc;
}

/* the waterfall pauses while the radio is keyed (what the RX chain delivers
 * then is our own signal or a muted path, saturated rows) and for a moment
 * after unkeying */
#define WF_SETTLE_US (300 * G_TIME_SPAN_MILLISECOND)
static void on_row(const float *db, guint nbins, double bin_hz, gint64 t_us, gpointer user)
{
  FtxWindow *win = user;
  if (win->radio_keyed || t_us - win->unkeyed_at_us < WF_SETTLE_US) return;
  ftx_waterfall_push_row(win->wf, db, nbins, bin_hz, t_us);
}

static void on_vfo(double hz, gpointer user)
{
  FtxWindow *win = user;
  if (hz != win->dial_hz) win->dial_changed_us = g_get_real_time();
  win->dial_hz = hz;
  int nb = ftx_band_for_hz(hz);
  if (win->cur_band != G_MININT && nb != win->cur_band) {
    if (win->psk_on) ftx_pskreporter_send(win->psk, FALSE);   /* mainwindow.cpp: upload any queued spots on a band change */
    clear_decodes(win);
  }
  win->cur_band = nb;
  update_dial(win);
  sync_band_dd(win);
  send_status(win);
}

static void set_audio_status(FtxWindow *win, gboolean tx)
{
  if (!win->connected) { ftx_status_bar_set_audio(win->sb, "● no audio", FTX_STATUS_DIM); return; }
  if (tx) ftx_status_bar_set_audio(win->sb, "● radio keyed · not decoding", FTX_STATUS_TX);
  else ftx_status_bar_set_audio(win->sb, win->s->ft4 ? "● RX  FT4 · 12 kHz TCI audio" : "● RX  FT8 · 12 kHz TCI audio", FTX_STATUS_OK);
}

static void on_tx(gboolean tx, gpointer user)
{
  FtxWindow *win = user;
  win->radio_keyed = tx;
  if (!tx) win->unkeyed_at_us = g_get_real_time();
  set_audio_status(win, tx);
}

static void set_tci_status(FtxWindow *win)
{
  char buf[256];
  if (win->connecting) {
    snprintf(buf, sizeof buf, "● TCI connecting to %s…", win->s->tci_server[0] ? win->s->tci_server : "the local radio");
    ftx_status_bar_set_tci(win->sb, buf, FTX_STATUS_DIM);
  } else if (win->connected) {
    const char *dev = ftx_rx_engine_device(win->eng);
    char *mode = g_ascii_strup(ftx_rx_engine_mode(win->eng), -1);
    /* the transport in use: "socket" for the Unix socket, else the host:port */
    const char *ep = ftx_rx_engine_endpoint(win->eng);
    const char *where = g_str_has_prefix(ep, "unix:") ? "socket" : g_str_has_prefix(ep, "ws://") ? ep + 5 : ep;
    snprintf(buf, sizeof buf, "● TCI %s %s  %s", dev[0] ? dev : "server", where, mode);
    g_free(mode);
    ftx_status_bar_set_tci(win->sb, buf, FTX_STATUS_OK);
  } else {
    ftx_status_bar_set_tci(win->sb, "● TCI disconnected", FTX_STATUS_ERROR);
  }
  logger_status(win);
  psk_apply(win);                  /* spotting follows the radio connection */
}

static void on_radio_mode(const char *mode, gpointer user)
{
  (void)mode;
  FtxWindow *win = user;
  update_dial(win);
  set_tci_status(win);
}

static void on_closed(gpointer user)
{
  FtxWindow *win = user;
  halt_tx(win);
  ftx_rx_engine_disconnect(win->eng);
  win->connected = FALSE;
  ftx_qso_panel_set_tx_available(win->qso, FALSE, TX_UNAVAILABLE);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(win->monitor_btn), FALSE);
  set_tci_status(win);
  set_audio_status(win, FALSE);
  update_dial(win);
  cancel_digu(win);
  sync_band_dd(win);
  toast(win, "The TCI server closed the connection");
}

/* ---- connecting ------------------------------------------------------------ */

struct connect_args { char server[160]; };

static void connect_thread(GTask *task, gpointer src, gpointer data, GCancellable *c)
{
  (void)c;
  FtxWindow *win = src;
  struct connect_args *a = data;
  GError *err = NULL;
  if (ftx_rx_engine_connect(win->eng, a->server[0] ? a->server : NULL, &err)) g_task_return_boolean(task, TRUE);
  else g_task_return_error(task, err);
}

static void connect_done(GObject *src, GAsyncResult *res, gpointer data)
{
  (void)data;
  FtxWindow *win = FTX_WINDOW(src);
  GError *err = NULL;
  win->connecting = FALSE;
  if (g_task_propagate_boolean(G_TASK(res), &err)) {
    win->connected = TRUE;
    win->dial_hz = ftx_rx_engine_vfo_hz(win->eng);
    win->dial_changed_us = g_get_real_time();
    ftx_waterfall_clear(win->wf);
    ftx_qso_panel_set_tx_available(win->qso, TRUE, NULL);
  } else {
    win->connected = FALSE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(win->monitor_btn), FALSE);
    toast(win, err->message);
    g_error_free(err);
  }
  set_tci_status(win);
  set_audio_status(win, win->connected && ftx_rx_engine_tx(win->eng));
  update_dial(win);
  sync_band_dd(win);
  send_status(win);
}

static void do_connect(FtxWindow *win)
{
  if (win->connected || win->connecting) return;
  win->connecting = TRUE;
  set_tci_status(win);
  struct connect_args *a = g_new0(struct connect_args, 1);
  g_strlcpy(a->server, win->s->tci_server, sizeof a->server);
  GTask *task = g_task_new(win, NULL, connect_done, NULL);
  g_task_set_task_data(task, a, g_free);
  g_task_run_in_thread(task, connect_thread);
  g_object_unref(task);
}

static void do_disconnect(FtxWindow *win)
{
  if (!win->connected) return;
  halt_tx(win);
  ftx_rx_engine_disconnect(win->eng);
  win->connected = FALSE;
  ftx_qso_panel_set_tx_available(win->qso, FALSE, TX_UNAVAILABLE);
  cancel_digu(win);
  set_tci_status(win);
  set_audio_status(win, FALSE);
  update_dial(win);
  sync_band_dd(win);
}

/* ---- UI handlers ------------------------------------------------------------ */

static void on_monitor(GtkToggleButton *b, gpointer user)
{
  FtxWindow *win = user;
  if (gtk_toggle_button_get_active(b)) do_connect(win); else do_disconnect(win);
}

static void apply_mode(FtxWindow *win)
{
  ftx_rx_engine_set_ft4(win->eng, win->s->ft4);
  ftx_waterfall_set_period(win->wf, period_s(win));
  ftx_waterfall_set_bandwidth(win->wf, bandwidth_hz(win));
  set_audio_status(win, win->connected && ftx_rx_engine_tx(win->eng));
  update_card(win);
  send_status(win);
}

static void on_mode(GObject *dd, GParamSpec *ps, gpointer user)
{
  (void)ps;
  FtxWindow *win = user;
  win->s->ft4 = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd)) == 1;
  apply_mode(win);
  clear_decodes(win);
  if (win->connected) {
    long hz = working_hz(win, ftx_band_for_hz(win->dial_hz));
    if (hz > 0 && (long)(win->dial_hz + 0.5) != hz) tune_radio(win, hz);
  }
}

static void on_rx_clicked(FtxWaterfall *wf, double hz, gpointer user) { (void)wf; set_rx_hz(user, (int)(hz + 0.5)); }
static void on_tx_clicked(FtxWaterfall *wf, double hz, gpointer user) { (void)wf; set_tx_hz(user, (int)(hz + 0.5)); }

static void on_decode_activated(FtxDecodeList *l, gpointer row, gpointer user)
{
  (void)l;
  FtxWindow *win = user;
  GdkModifierType mods = 0;
  GdkDisplay *disp = gtk_widget_get_display(GTK_WIDGET(win));
  GdkSeat *seat = gdk_display_get_default_seat(disp);
  GdkDevice *kb = seat ? gdk_seat_get_keyboard(seat) : NULL;
  if (kb) mods = gdk_device_get_modifier_state(kb);
  process_message(win, row, TRUE, (mods & GDK_SHIFT_MASK) != 0, (mods & GDK_CONTROL_MASK) != 0);
}

static void on_qso_changed(FtxQsoPanel *q, gpointer user)
{
  FtxWindow *win = user;
  const char *call = ftx_qso_panel_get_dx_call(q), *grid = ftx_qso_panel_get_dx_grid(q);
  gboolean dx_changed = strcmp(call, win->his_call) != 0 || strcmp(grid, win->his_grid) != 0;
  if (dx_changed) {
    set_dx(win, call, grid);
    if (!call[0]) { win->progress = CALLING; set_ntx(win, 6); }
  }
  set_tx_first(win, ftx_qso_panel_get_tx_first(q));
  win->s->hold_tx = ftx_qso_panel_get_hold(q);
  win->s->tx_eq_rx = ftx_qso_panel_get_tx_eq_rx(q);
  win->s->auto_seq = ftx_qso_panel_get_auto_seq(q);
  win->s->report = ftx_qso_panel_get_report(q);
  win->ntx = ftx_qso_panel_get_next(q) + 1;
  int tx = ftx_qso_panel_get_tx_hz(q);
  if (tx != win->s->tx_hz) set_tx_hz(win, tx);
  if (win->s->tx_eq_rx && win->s->tx_hz != win->s->rx_hz) set_tx_hz(win, win->s->rx_hz);
  gen_messages(win);
}

static void on_qso_action(FtxQsoPanel *q, int action, gpointer user)
{
  FtxWindow *win = user;
  switch (action) {
  case FTX_QSO_ACTION_CALL_CQ:
    win->progress = CALLING;
    win->calling_cq = TRUE;
    set_ntx(win, 6);
    rearm(win);
    if (win->connected) {
      win->tx_enabled = TRUE;
      ftx_qso_panel_set_tx_enabled(q, TRUE);
    }
    update_card(win);
    break;
  case FTX_QSO_ACTION_ENABLE_TX:
    win->tx_enabled = ftx_qso_panel_get_tx_enabled(q) && win->connected;
    if (win->tx_enabled) { rearm(win); win->tx_period_idx = -1; }
    update_card(win);
    send_status(win);
    break;
  case FTX_QSO_ACTION_HALT_TX:
    halt_tx(win);
    break;
  case FTX_QSO_ACTION_TUNE:
    on_tune(win, ftx_qso_panel_get_tune(q));
    break;
  case FTX_QSO_ACTION_LOG_QSO:
    log_qso(win, FALSE);
    break;
  default:
    break;
  }
}

static void apply_settings(FtxWindow *win)
{
  ftx_waterfall_set_palette(win->wf, win->s->palette);
  ftx_waterfall_set_filter_opacity(win->wf, win->s->filter_op);
  ftx_waterfall_set_show_labels(win->wf, win->s->wf_labels);
  ftx_waterfall_set_span(win->wf, 0, MAX(win->s->nfb, 1000));
  ftx_rx_engine_set_rows_per_second(win->eng, win->s->rows_per_s);
  ftx_decode_list_set_order(win->band, win->s->newest_first);
  ftx_decode_list_set_order(win->rxl, win->s->newest_first);
  ftx_decode_list_set_follow(win->band, win->s->follow_new);
  ftx_decode_list_set_follow(win->rxl, win->s->follow_new);
  ftx_status_bar_set_clock_health(win->sb, win->s->show_dt_health, FALSE, 0, win->s->clock_warn_dt);
  if (!win->s->all_txt && win->all_txt) { fclose(win->all_txt); win->all_txt = NULL; }
  update_title(win);
  sync_contest(win);
  gen_messages(win);
  apply_decoder_params(win);
  logger_apply(win);
  psk_apply(win);
}

static void on_prefs_changed(gpointer user)
{
  FtxWindow *win = user;
  apply_settings(win);
  ftx_settings_save(win->s);
}

static void act_preferences(GSimpleAction *a, GVariant *p, gpointer user)
{
  (void)a; (void)p;
  FtxWindow *win = user;
  adw_dialog_present(ftx_preferences_new(win->s, on_prefs_changed, win), GTK_WIDGET(win));
}

static void act_clear(GSimpleAction *a, GVariant *p, gpointer user)
{
  (void)a; (void)p;
  FtxWindow *win = user;
  clear_decodes(win);
}

static void act_about(GSimpleAction *a, GVariant *p, gpointer user)
{
  (void)a; (void)p;
  FtxWindow *win = user;
  AdwDialog *dlg = adw_about_dialog_new();
  AdwAboutDialog *ad = ADW_ABOUT_DIALOG(dlg);
  adw_about_dialog_set_application_name(ad, "FTX for Linux");
  adw_about_dialog_set_application_icon(ad, "cz.ok1br.ftx_for_linux");
  adw_about_dialog_set_version(ad, FTX_VERSION);
  adw_about_dialog_set_developer_name(ad, "Richard Fakenberg, OK1BR");
  adw_about_dialog_set_comments(ad, "FT8 and FT4 for TCI radios.  The decoders are ported by hand from WSJT-X "
                                    "and are bit-exact against the original.");
  adw_about_dialog_set_website(ad, "https://github.com/OK1BR/ftx-for-linux");
  adw_about_dialog_set_issue_url(ad, "https://github.com/OK1BR/ftx-for-linux/issues");
  adw_about_dialog_set_copyright(ad, "© 2026 Richard Fakenberg, OK1BR");
  adw_about_dialog_set_license_type(ad, GTK_LICENSE_GPL_3_0);
  char *dbg = ftx_window_debug_info(win);
  adw_about_dialog_set_debug_info(ad, dbg);
  g_free(dbg);
  const char *wsjtx[] = {
    "WSJT-X v3.0.2 — the FT8/FT4 decoders, encoders, the 77-bit message codec, the QSO logic and the PSK Reporter client are ported from it. "
    "Copyright (C) 2001-2026 by Joe Taylor K1JT, Bill Somerville G4WJS, Steve Franke K9AN, Nico Palermo IV3NWV, "
    "Uwe Risse DG2YCB, Brian Moran N9ADG, Roger Rehr W3SZ, John Nelson G4KLA, Charlie Suckling DL3WDG and "
    "Terrell Deppe KJ5HST.  https://github.com/WSJTX/wsjtx",
    NULL };
  adw_about_dialog_add_acknowledgement_section(ad, "Ported from", wsjtx);
  const char *family[] = { "sdr-for-linux, icom-for-linux — the TCI radios", "log-for-linux — the logbook (WSJT-X UDP)", NULL };
  adw_about_dialog_add_acknowledgement_section(ad, "Family", family);
  adw_dialog_present(dlg, GTK_WIDGET(win));
}

char *ftx_window_debug_info(FtxWindow *win)
{
  char fftw[64], psk[400], contest[128];
  snprintf(fftw, sizeof fftw, "%s", fftwf_version);
  if (win->s->contest)
    snprintf(contest, sizeof contest, "on, CQ tag %s, %s, %s", ftx_msg_cq_tag_ok(win->s->contest_tag) ? win->s->contest_tag : "none",
             win->s->contest_no73 ? "no 73 after RR73" : "73 after RR73",
             win->s->contest_rpt_first ? "my report before RR73" : "RR73 at once");
  else snprintf(contest, sizeof contest, "off");
  if (!win->s->psk_enable) {
    snprintf(psk, sizeof psk, "off");
  } else {
    FtxPskState st;
    ftx_pskreporter_get_state(win->psk, &st);
    const char *o = g_getenv("FTX_PSKREPORTER");
    snprintf(psk, sizeof psk, "on (%s), %s, %s, %u spots in %u reports, %u queued%s%s", win->psk_on ? "spotting" : "waiting for the radio or the station data",
             o ? o : FTX_PSK_HOST, win->s->psk_tcp ? "TCP" : "UDP", st.spots_sent, st.packets_sent, st.pending,
             st.error ? ", last error: " : "", st.error ? st.error : "");
  }
  return g_strdup_printf(
    "FTX for Linux %s\n"
    "GTK %u.%u.%u, libadwaita %u.%u.%u, GSK_RENDERER=%s\n"
    "Decoders: ported from WSJT-X v3.0.2 (git ccdfaf3); %s\n"
    "TCI: %s (configured: %s) — %s%s%s%s\n"
    "Mode %s, Rx %d Hz, Tx %d Hz, depth %d, AP %s, range %d–%d Hz\n"
    "Contest mode: %s\n"
    "Locators heard: %u stations\n"
    "PSK Reporter: %s\n"
    "Config: %s\n"
    "Data: %s\n"
    "cty.dat: %s%s%s%s",
    FTX_VERSION,
    gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version(),
    adw_get_major_version(), adw_get_minor_version(), adw_get_micro_version(),
    g_getenv("GSK_RENDERER") ? g_getenv("GSK_RENDERER") : "default",
    fftw,
    win->connected ? ftx_rx_engine_endpoint(win->eng) : "-",
    win->s->tci_server[0] ? win->s->tci_server : "automatic: sdr-for-linux socket, then ws://127.0.0.1:40001",
    win->connected ? "connected, device \"" : "not connected",
    win->connected ? ftx_rx_engine_device(win->eng) : "",
    win->connected ? "\", protocol " : "",
    win->connected ? ftx_rx_engine_protocol(win->eng) : "",
    win->s->ft4 ? "FT4" : "FT8", win->s->rx_hz, win->s->tx_hz, win->s->depth, win->s->ap ? "on" : "off",
    win->s->nfa, win->s->nfb,
    contest,
    ftx_heard_count(win->heard),
    psk,
    ftx_settings_path(), ftx_settings_data_dir(),
    win->cty ? "VER" : "not found", win->cty && ftx_cty_version(win->cty) ? ftx_cty_version(win->cty) : "",
    win->cty ? " " : "", win->cty ? win->cty_path : "");
}

static gboolean on_close_request(GtkWindow *w, gpointer user)
{
  (void)user;
  FtxWindow *win = FTX_WINDOW(w);
  win->s->win_max = gtk_window_is_maximized(w);
  if (!win->s->win_max) gtk_window_get_default_size(w, &win->s->win_w, &win->s->win_h);
  win->s->paned_pos = gtk_paned_get_position(GTK_PANED(win->paned));
  win->s->lists_pos = gtk_paned_get_position(GTK_PANED(win->lists));
  ftx_settings_save(win->s);
  return FALSE;
}

/* ---- construction ------------------------------------------------------------ */

static void ftx_window_dispose(GObject *obj)
{
  FtxWindow *win = FTX_WINDOW(obj);
  if (win->tick_id) { g_source_remove(win->tick_id); win->tick_id = 0; }
  cancel_digu(win);
  g_clear_pointer(&win->udp, ftx_wsjtx_udp_free);     /* sends Close */
  if (win->psk) { ftx_pskreporter_set_state_cb(win->psk, NULL, NULL); ftx_pskreporter_free(win->psk); win->psk = NULL; }
  g_clear_pointer(&win->b4, g_hash_table_unref);
  g_clear_pointer(&win->newdx, g_hash_table_unref);
  g_clear_pointer(&win->heard, ftx_heard_free);
  if (win->tx) { ftx_tx_engine_free(win->tx); win->tx = NULL; }
  if (win->eng) { ftx_rx_engine_free(win->eng); win->eng = NULL; }
  if (win->all_txt) { fclose(win->all_txt); win->all_txt = NULL; }
  g_clear_pointer(&win->pc, g_free);
  g_clear_pointer(&win->cty, ftx_cty_free);
  g_clear_pointer(&win->cty_path, g_free);
  G_OBJECT_CLASS(ftx_window_parent_class)->dispose(obj);
}

static void ftx_window_class_init(FtxWindowClass *klass)
{
  G_OBJECT_CLASS(klass)->dispose = ftx_window_dispose;
}

static void ftx_window_init(FtxWindow *win) { (void)win; }

GtkWidget *ftx_window_new(AdwApplication *app, FtxSettings *s)
{
  FtxWindow *win = g_object_new(FTX_TYPE_WINDOW, "application", app, NULL);
  win->s = s;
  win->cty_path = ftx_cty_locate();
  if (win->cty_path) {
    GError *err = NULL;
    win->cty = ftx_cty_load(win->cty_path, &err);
    if (win->cty) g_message("cty.dat %s (VER%s, %u entities)", win->cty_path,
                            ftx_cty_version(win->cty) ? ftx_cty_version(win->cty) : "?", ftx_cty_n_entities(win->cty));
    else { g_warning("cty.dat %s: %s", win->cty_path, err ? err->message : "parse failed"); g_clear_error(&err); }
  } else g_warning("cty.dat not found — no country for the DX station");
  win->pc = g_new0(ftx_pack77_ctx, 1);
  ftx_pack77_init(win->pc);
  win->eng = ftx_rx_engine_new(g_main_context_default());
  ftx_rx_engine_set_decode_cb(win->eng, on_decode, win);
  ftx_rx_engine_set_period_cb(win->eng, on_period, win);
  ftx_rx_engine_set_row_cb(win->eng, on_row, win);
  ftx_rx_engine_set_vfo_cb(win->eng, on_vfo, win);
  ftx_rx_engine_set_mode_cb(win->eng, on_radio_mode, win);
  ftx_rx_engine_set_tx_cb(win->eng, on_tx, win);
  ftx_rx_engine_set_closed_cb(win->eng, on_closed, win);
  win->tx = ftx_tx_engine_new(g_main_context_default());
  win->b4 = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  win->newdx = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  win->heard = ftx_heard_new();
  win->udp = ftx_wsjtx_udp_new("FTX for Linux", FTX_VERSION, "");
  ftx_wsjtx_udp_set_highlight_cb(win->udp, on_highlight, win);
  ftx_wsjtx_udp_set_halt_cb(win->udp, on_halt_request, win);
  win->psk = ftx_pskreporter_new("FTX for Linux v" FTX_VERSION);
  ftx_pskreporter_set_state_cb(win->psk, on_psk_state, win);
  {
    /* FTX_PSKREPORTER=host:port sends the reports to a local test collector
     * instead of report.pskreporter.info:4739 */
    const char *o = g_getenv("FTX_PSKREPORTER");
    const char *colon = o ? strrchr(o, ':') : NULL;
    if (colon && colon > o && atoi(colon + 1) > 0 && atoi(colon + 1) < 65536) {
      char *host = g_strndup(o, (gsize)(colon - o));
      ftx_pskreporter_set_server(win->psk, host, (guint16)atoi(colon + 1));
      g_message("PSK Reporter collector overridden: %s", o);
      g_free(host);
    }
  }
  ftx_tx_engine_set_state_cb(win->tx, on_tx_state, win);
  win->progress = CALLING;
  win->ntx = 6;
  win->tx_period_idx = -1;

  gtk_window_set_title(GTK_WINDOW(win), "FTX for Linux");
  gtk_window_set_default_size(GTK_WINDOW(win), s->win_w > 0 ? s->win_w : 1180, s->win_h > 0 ? s->win_h : 960);
  if (s->win_max) gtk_window_maximize(GTK_WINDOW(win));
  g_signal_connect(win, "close-request", G_CALLBACK(on_close_request), NULL);
  {
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), win);
    gtk_widget_add_controller(GTK_WIDGET(win), keys);
  }

  /* actions */
  const GActionEntry entries[] = {
    { "preferences", act_preferences, NULL, NULL, NULL, { 0 } },
    { "clear", act_clear, NULL, NULL, NULL, { 0 } },
    { "about", act_about, NULL, NULL, NULL, { 0 } },
  };
  g_action_map_add_action_entries(G_ACTION_MAP(win), entries, G_N_ELEMENTS(entries), win);

  /* header bar */
  GtkWidget *hdr = adw_header_bar_new();
  win->title = adw_window_title_new("FTX for Linux", "");
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(hdr), win->title);
  GtkWidget *dialbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  win->dial = gtk_label_new("");
  gtk_widget_add_css_class(win->dial, "dial");
  gtk_widget_set_tooltip_text(win->dial, "Dial frequency of the radio (TCI)");
  win->modelab = gtk_label_new("");
  gtk_widget_add_css_class(win->modelab, "band");
  gtk_box_append(GTK_BOX(dialbox), win->dial);
  gtk_box_append(GTK_BOX(dialbox), win->modelab);
  /* contest mode shows here too, drawn by the program like the TX badge */
  win->contest_badge = gtk_label_new("CONTEST");
  gtk_widget_add_css_class(win->contest_badge, "badge");
  gtk_widget_add_css_class(win->contest_badge, "contest");
  gtk_widget_set_valign(win->contest_badge, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(win->contest_badge, "Contest mode is on: the CQ carries the contest tag, a QSO starts with the grid (Tx1), "
                                                  "the band switcher uses the contest frequencies");
  gtk_widget_set_visible(win->contest_badge, FALSE);
  gtk_box_append(GTK_BOX(dialbox), win->contest_badge);
  adw_header_bar_pack_start(ADW_HEADER_BAR(hdr), dialbox);
  GMenu *menu = g_menu_new();
  g_menu_append(menu, "Preferences", "win.preferences");
  g_menu_append(menu, "Clear decodes", "win.clear");
  g_menu_append(menu, "About FTX for Linux", "win.about");
  GtkWidget *mb = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), "open-menu-symbolic");
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(mb), G_MENU_MODEL(menu));
  g_object_unref(menu);
  adw_header_bar_pack_end(ADW_HEADER_BAR(hdr), mb);
  /* the family header (sdr-for-linux, skimmer-for-linux): icon buttons with
   * tooltips, the menu last; pack_end packs right to left (Richard 2026-10-11:
   * "v té horní liště by měly být ikony jako v sdr") */
  win->monitor_btn = gtk_toggle_button_new();
  gtk_button_set_icon_name(GTK_BUTTON(win->monitor_btn), "network-transmit-receive-symbolic");
  gtk_widget_set_tooltip_text(win->monitor_btn, "Monitor: connect to the TCI server and decode");
  g_signal_connect(win->monitor_btn, "toggled", G_CALLBACK(on_monitor), win);
  adw_header_bar_pack_end(ADW_HEADER_BAR(hdr), win->monitor_btn);
  win->mode_dd = gtk_drop_down_new_from_strings((const char *[]){ "FT8", "FT4", NULL });
  gtk_drop_down_set_selected(GTK_DROP_DOWN(win->mode_dd), s->ft4 ? 1 : 0);
  gtk_widget_set_tooltip_text(win->mode_dd, "Mode");
  gtk_widget_set_valign(win->mode_dd, GTK_ALIGN_CENTER);
  g_signal_connect(win->mode_dd, "notify::selected", G_CALLBACK(on_mode), win);
  adw_header_bar_pack_end(ADW_HEADER_BAR(hdr), win->mode_dd);
  {
    const char *names[FTX_NBANDS + 1];
    for (int b = 0; b < FTX_NBANDS; b++) names[b] = ftx_bands[b].name;
    names[FTX_NBANDS] = NULL;
    win->band_dd = gtk_drop_down_new_from_strings(names);
  }
  gtk_drop_down_set_selected(GTK_DROP_DOWN(win->band_dd), GTK_INVALID_LIST_POSITION);
  gtk_widget_set_tooltip_text(win->band_dd, "Band: tunes the radio to the mode's working frequency (Preferences › Frequencies; the contest one in contest mode) and switches it to DIGU");
  gtk_widget_set_valign(win->band_dd, GTK_ALIGN_CENTER);
  gtk_widget_set_sensitive(win->band_dd, FALSE);
  g_signal_connect(win->band_dd, "notify::selected", G_CALLBACK(on_band), win);
  adw_header_bar_pack_end(ADW_HEADER_BAR(hdr), win->band_dd);
  /* a drop-down like the mode's, not a button of its own kind (Richard
   * 2026-12-01: "moc mi na tu lištu nezapadne … stejný přepínač, jako je ft8/4") */
  win->contest_dd = gtk_drop_down_new_from_strings((const char *[]){ "Normal", "Contest", NULL });
  gtk_drop_down_set_selected(GTK_DROP_DOWN(win->contest_dd), s->contest ? 1 : 0);
  gtk_widget_set_tooltip_text(win->contest_dd, "Operating: Normal, or Contest (standard messages, e.g. the FT Challenge) — CQ with the contest tag, every QSO starts "
                                               "with the grid, the band switcher goes to the contest frequencies; Preferences › Station › Contest");
  gtk_widget_set_valign(win->contest_dd, GTK_ALIGN_CENTER);
  g_signal_connect(win->contest_dd, "notify::selected", G_CALLBACK(on_contest), win);
  adw_header_bar_pack_end(ADW_HEADER_BAR(hdr), win->contest_dd);

  /* waterfall over the lower panes */
  win->wf = FTX_WATERFALL(ftx_waterfall_new());
  g_signal_connect(win->wf, "rx-clicked", G_CALLBACK(on_rx_clicked), win);
  g_signal_connect(win->wf, "tx-clicked", G_CALLBACK(on_tx_clicked), win);
  /* one column (Richard 2026-10-11): the period line and the console under
   * the waterfall, the two lists beneath with a draggable divider */
  GtkWidget *lower = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  win->line = gtk_drawing_area_new();
  gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(win->line), 8);
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(win->line), draw_period_line, win, NULL);
  gtk_widget_set_tooltip_text(win->line, "The period: green while receiving, red in our transmit slot");
  win->band = FTX_DECODE_LIST(ftx_decode_list_new("Band activity"));
  win->rxl = FTX_DECODE_LIST(ftx_decode_list_new("Rx frequency"));
  g_signal_connect(win->band, "decode-activated", G_CALLBACK(on_decode_activated), win);
  g_signal_connect(win->rxl, "decode-activated", G_CALLBACK(on_decode_activated), win);
  win->qso = FTX_QSO_PANEL(ftx_qso_panel_new());
  g_signal_connect(win->qso, "changed", G_CALLBACK(on_qso_changed), win);
  g_signal_connect(win->qso, "action", G_CALLBACK(on_qso_action), win);
  win->lists = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_paned_set_start_child(GTK_PANED(win->lists), GTK_WIDGET(win->band));
  gtk_paned_set_end_child(GTK_PANED(win->lists), GTK_WIDGET(win->rxl));
  gtk_paned_set_shrink_start_child(GTK_PANED(win->lists), FALSE);
  gtk_paned_set_shrink_end_child(GTK_PANED(win->lists), FALSE);
  gtk_paned_set_resize_start_child(GTK_PANED(win->lists), FALSE);   /* Band activity keeps its width, Rx frequency takes the rest */
  gtk_paned_set_position(GTK_PANED(win->lists), s->lists_pos > 0 ? s->lists_pos : 820);
  gtk_widget_set_vexpand(win->lists, TRUE);
  gtk_box_append(GTK_BOX(lower), win->line);
  gtk_box_append(GTK_BOX(lower), GTK_WIDGET(win->qso));
  gtk_box_append(GTK_BOX(lower), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
  gtk_box_append(GTK_BOX(lower), win->lists);
  win->paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
  gtk_paned_set_start_child(GTK_PANED(win->paned), GTK_WIDGET(win->wf));
  gtk_paned_set_end_child(GTK_PANED(win->paned), lower);
  gtk_paned_set_position(GTK_PANED(win->paned), s->paned_pos > 0 ? s->paned_pos : 300);
  gtk_paned_set_resize_start_child(GTK_PANED(win->paned), FALSE);
  gtk_widget_set_vexpand(win->paned, TRUE);

  win->sb = FTX_STATUS_BAR(ftx_status_bar_new());
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append(GTK_BOX(v), hdr);
  gtk_box_append(GTK_BOX(v), win->paned);
  gtk_box_append(GTK_BOX(v), GTK_WIDGET(win->sb));
  win->toasts = adw_toast_overlay_new();
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(win->toasts), v);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(win), win->toasts);

  /* state from the settings */
  ftx_qso_panel_set_tx_available(win->qso, FALSE, TX_UNAVAILABLE);
  update_log_button(win);
  ftx_qso_panel_set_hold(win->qso, s->hold_tx);
  win->tx_first = s->tx_first;
  ftx_qso_panel_set_tx_first(win->qso, s->tx_first);
  ftx_qso_panel_set_tx_eq_rx(win->qso, s->tx_eq_rx);
  ftx_qso_panel_set_auto_seq(win->qso, s->auto_seq);
  ftx_qso_panel_set_report(win->qso, s->report);
  ftx_qso_panel_set_tx_hz(win->qso, s->tx_hz);
  ftx_qso_panel_set_next(win->qso, 5);
  ftx_waterfall_set_rx_hz(win->wf, s->rx_hz);
  ftx_waterfall_set_tx_hz(win->wf, s->tx_hz);
  {
    char note[24];
    snprintf(note, sizeof note, "Rx %d Hz", s->rx_hz);
    ftx_decode_list_set_note(win->rxl, note);
  }
  set_dx(win, "", "");
  apply_mode(win);
  apply_settings(win);
  set_tci_status(win);
  set_audio_status(win, FALSE);
  update_dial(win);
  win->cur_band = G_MININT;
  logger_apply(win);
  win->tick_id = g_timeout_add(100, tick, win);
  tick(win);
  if (s->connect_at_start) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(win->monitor_btn), TRUE);
  return GTK_WIDGET(win);
}
