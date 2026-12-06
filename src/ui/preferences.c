/* preferences.c — see preferences.h.  Copyright (C) 2026 Richard Fakenberg,
 * OK1BR.  GPL-3.0-or-later. */
#include "preferences.h"

#include <stdio.h>
#include <string.h>

#include "waterfall.h"
#include "app/bands.h"
#include "app/messages.h"

typedef struct {
  FtxSettings    *s;
  FtxPrefsChanged cb;
  gpointer        user;
} Ctx;

static void notify(Ctx *c) { if (c->cb) c->cb(c->user); }

static void on_switch(GObject *row, GParamSpec *ps, gpointer user)
{
  (void)ps;
  Ctx *c = user;
  gboolean *f = g_object_get_data(row, "field");
  *f = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
  notify(c);
}

static void on_spin(GObject *row, GParamSpec *ps, gpointer user)
{
  (void)ps;
  Ctx *c = user;
  double v = adw_spin_row_get_value(ADW_SPIN_ROW(row));
  int *fi = g_object_get_data(row, "field-int");
  double *fd = g_object_get_data(row, "field-double");
  if (fi) *fi = (int)(v + (v < 0 ? -0.5 : 0.5));
  if (fd) *fd = v;
  notify(c);
}

static void on_entry(GtkEditable *e, gpointer user)
{
  Ctx *c = user;
  char *f = g_object_get_data(G_OBJECT(e), "field");
  gsize n = (gsize)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(e), "field-size"));
  g_strlcpy(f, gtk_editable_get_text(e), n);
  g_strstrip(f);
  notify(c);
}

static void on_combo(GObject *row, GParamSpec *ps, gpointer user)
{
  (void)ps;
  Ctx *c = user;
  int *f = g_object_get_data(row, "field");
  int off = GPOINTER_TO_INT(g_object_get_data(row, "offset"));   /* stored value = index + offset */
  *f = (int)adw_combo_row_get_selected(ADW_COMBO_ROW(row)) + off;
  notify(c);
}

/* a slider row as sdr-for-linux's pref_slider: the scale and a numeric label as suffixes */
static void slider_label(GtkRange *r, gpointer label)
{
  const char *fmt = g_object_get_data(G_OBJECT(label), "fmt");
  char buf[32];
  snprintf(buf, sizeof buf, fmt, gtk_range_get_value(r));
  gtk_label_set_text(GTK_LABEL(label), buf);
}

static void on_slider(GtkRange *r, gpointer user)
{
  Ctx *c = user;
  int *f = g_object_get_data(G_OBJECT(r), "field");
  *f = (int)(gtk_range_get_value(r) + 0.5);
  notify(c);
}

static void slider(Ctx *c, GtkWidget *g, const char *title, const char *sub, double lo, double hi, int *field, const char *fmt)
{
  GtkWidget *r = adw_action_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  if (sub) adw_action_row_set_subtitle(ADW_ACTION_ROW(r), sub);
  GtkWidget *sc = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, 1);
  gtk_range_set_value(GTK_RANGE(sc), *field);
  gtk_widget_set_size_request(sc, 170, -1);
  gtk_widget_set_valign(sc, GTK_ALIGN_CENTER);
  gtk_scale_set_draw_value(GTK_SCALE(sc), FALSE);
  GtkWidget *lbl = gtk_label_new(NULL);
  gtk_label_set_width_chars(GTK_LABEL(lbl), 7);
  gtk_label_set_xalign(GTK_LABEL(lbl), 1.0);
  gtk_widget_add_css_class(lbl, "numeric");
  g_object_set_data_full(G_OBJECT(lbl), "fmt", g_strdup(fmt), g_free);
  slider_label(GTK_RANGE(sc), lbl);
  g_object_set_data(G_OBJECT(sc), "field", field);
  g_signal_connect(sc, "value-changed", G_CALLBACK(slider_label), lbl);
  g_signal_connect(sc, "value-changed", G_CALLBACK(on_slider), c);
  adw_action_row_add_suffix(ADW_ACTION_ROW(r), sc);
  adw_action_row_add_suffix(ADW_ACTION_ROW(r), lbl);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

static GtkWidget *group(AdwPreferencesPage *page, const char *title, const char *desc)
{
  GtkWidget *g = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(g), title);
  if (desc) adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(g), desc);
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(g));
  return g;
}

static void sw(Ctx *c, GtkWidget *g, const char *title, const char *sub, gboolean *field)
{
  GtkWidget *r = adw_switch_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  if (sub) adw_action_row_set_subtitle(ADW_ACTION_ROW(r), sub);
  adw_switch_row_set_active(ADW_SWITCH_ROW(r), *field);
  g_object_set_data(G_OBJECT(r), "field", field);
  g_signal_connect(r, "notify::active", G_CALLBACK(on_switch), c);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

static void spin(Ctx *c, GtkWidget *g, const char *title, const char *sub, double lo, double hi, double step,
                 int digits, int *fi, double *fd)
{
  GtkWidget *r = adw_spin_row_new_with_range(lo, hi, step);
  adw_spin_row_set_digits(ADW_SPIN_ROW(r), (guint)digits);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  if (sub) adw_action_row_set_subtitle(ADW_ACTION_ROW(r), sub);
  adw_spin_row_set_value(ADW_SPIN_ROW(r), fi ? *fi : *fd);
  if (fi) g_object_set_data(G_OBJECT(r), "field-int", fi);
  if (fd) g_object_set_data(G_OBJECT(r), "field-double", fd);
  g_signal_connect(r, "notify::value", G_CALLBACK(on_spin), c);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

static void entry(Ctx *c, GtkWidget *g, const char *title, char *field, gsize size)
{
  GtkWidget *r = adw_entry_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  gtk_editable_set_text(GTK_EDITABLE(r), field);
  g_object_set_data(G_OBJECT(r), "field", field);
  g_object_set_data(G_OBJECT(r), "field-size", GSIZE_TO_POINTER(size));
  g_signal_connect(r, "changed", G_CALLBACK(on_entry), c);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

static void combo(Ctx *c, GtkWidget *g, const char *title, const char *sub, const char *const *items, int *field)
{
  GtkWidget *r = adw_combo_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  if (sub) adw_action_row_set_subtitle(ADW_ACTION_ROW(r), sub);
  adw_combo_row_set_model(ADW_COMBO_ROW(r), G_LIST_MODEL(gtk_string_list_new(items)));
  adw_combo_row_set_selected(ADW_COMBO_ROW(r), (guint)MAX(*field, 0));
  g_object_set_data(G_OBJECT(r), "field", field);
  g_signal_connect(r, "notify::selected", G_CALLBACK(on_combo), c);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

/* The contest CQ tag: one to four letters, upper case as it is transmitted
 * ("ftc" is taken as "FTC"); empty = a plain CQ.  Anything else is not stored. */
static void on_tag_entry(GtkEditable *e, gpointer user)
{
  Ctx *c = user;
  char *f = g_object_get_data(G_OBJECT(e), "field");
  gsize n = (gsize)GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(e), "field-size"));
  char *t = g_ascii_strup(gtk_editable_get_text(e), -1);
  g_strstrip(t);
  if (!t[0] || ftx_msg_cq_tag_ok(t)) {
    g_strlcpy(f, t, n);
    gtk_widget_remove_css_class(GTK_WIDGET(e), "error");
    notify(c);
  } else {
    gtk_widget_add_css_class(GTK_WIDGET(e), "error");
  }
  g_free(t);
}

static void tag_entry(Ctx *c, GtkWidget *g, const char *title, char *field, gsize size)
{
  GtkWidget *r = adw_entry_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  gtk_editable_set_text(GTK_EDITABLE(r), field);
  g_object_set_data(G_OBJECT(r), "field", field);
  g_object_set_data(G_OBJECT(r), "field-size", GSIZE_TO_POINTER(size));
  g_signal_connect(r, "changed", G_CALLBACK(on_tag_entry), c);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

/* A working frequency in MHz ("14.074", "7.0475"); empty = no frequency on
 * that band.  A comma is taken as the decimal mark too.  Stored in Hz. */
static void on_freq_entry(GtkEditable *e, gpointer user)
{
  Ctx *c = user;
  int *field = g_object_get_data(G_OBJECT(e), "field");
  char *t = g_strdup(gtk_editable_get_text(e));
  g_strstrip(t);
  for (char *p = t; *p; p++) if (*p == ',') *p = '.';
  char *end = t;
  double mhz = t[0] ? g_ascii_strtod(t, &end) : 0.0;
  if (!t[0] || (*end == '\0' && mhz > 0 && mhz < 2000)) {
    *field = t[0] ? (int)(mhz * 1e6 + 0.5) : 0;
    gtk_widget_remove_css_class(GTK_WIDGET(e), "error");
    notify(c);
  } else {
    gtk_widget_add_css_class(GTK_WIDGET(e), "error");
  }
  g_free(t);
}

static void freq_entry(Ctx *c, GtkWidget *g, const char *title, int *field)
{
  GtkWidget *r = adw_entry_row_new();
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
  char t[24] = "";
  if (*field > 0) {
    g_ascii_formatd(t, sizeof t, "%.6f", *field / 1e6);
    char *dot = strchr(t, '.');
    if (dot) {                                   /* at least three decimals, no trailing zeros */
      char *end = t + strlen(t);
      while (end > dot + 4 && end[-1] == '0') *--end = '\0';
    }
  }
  gtk_editable_set_text(GTK_EDITABLE(r), t);
  g_object_set_data(G_OBJECT(r), "field", field);
  g_signal_connect(r, "changed", G_CALLBACK(on_freq_entry), c);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
}

static AdwPreferencesPage *page(AdwPreferencesDialog *d, const char *title, const char *name, const char *icon)
{
  GtkWidget *p = adw_preferences_page_new();
  adw_preferences_page_set_title(ADW_PREFERENCES_PAGE(p), title);
  adw_preferences_page_set_name(ADW_PREFERENCES_PAGE(p), name);
  adw_preferences_page_set_icon_name(ADW_PREFERENCES_PAGE(p), icon);
  adw_preferences_dialog_add(d, ADW_PREFERENCES_PAGE(p));
  return ADW_PREFERENCES_PAGE(p);
}

AdwDialog *ftx_preferences_new(FtxSettings *s, FtxPrefsChanged changed, gpointer user)
{
  Ctx *c = g_new0(Ctx, 1);
  c->s = s; c->cb = changed; c->user = user;
  AdwDialog *d = ADW_DIALOG(adw_preferences_dialog_new());
  g_object_set_data_full(G_OBJECT(d), "ctx", c, g_free);
  adw_dialog_set_title(d, "Preferences");
  /* wide enough for the six page tabs to stay in the header bar under a
   * large-font theme (libadwaita moves them to a bottom bar when the
   * switcher does not fit); sdr-for-linux uses 1000 for five */
  adw_dialog_set_content_width(d, 1120);
  adw_dialog_set_content_height(d, 720);
  AdwPreferencesDialog *pd = ADW_PREFERENCES_DIALOG(d);

  AdwPreferencesPage *p = page(pd, "Station", "station", "avatar-default-symbolic");
  GtkWidget *g = group(p, "Operator", "Used in every message and for a-priori decoding.");
  entry(c, g, "Callsign", s->call, sizeof s->call);
  entry(c, g, "Grid locator", s->grid, sizeof s->grid);
  g = group(p, "Messages", NULL);
  sw(c, g, "Skip Tx1", "start a QSO with the report (Tx2) instead of the grid (Tx1); contest mode always starts with the grid", &s->skip_tx1);
  sw(c, g, "RR73 instead of RRR", "Tx4 ends the QSO with RR73", &s->rr73);
  sw(c, g, "Double-click enables TX", "a double-click on a decode selects the station and starts calling in our next period; off = it only selects", &s->dclick_tx);
  g = group(p, "When nobody answers", "TX switches itself off and the console says why.  0 = no limit.");
  spin(c, g, "CQ calls", "CQs sent without an answer", 0, 99, 1, 0, &s->max_cq, NULL);
  spin(c, g, "Calls to a station", "the same step of a QSO sent again and again: the first call, a report, RRR", 0, 99, 1, 0, &s->max_repeats, NULL);
  spin(c, g, "Watchdog, minutes", "the same message for this long, a CQ or not", 0, 60, 1, 0, &s->watchdog_min, NULL);
  g = group(p, "Contest", "For contests worked with the standard messages — grid and report, as in the FT Challenge.  The Normal / Contest switch in the header "
                          "selects it: the CQ carries the tag, a QSO always starts with the grid (Tx1), and the band switcher goes to the "
                          "contest frequencies (Frequencies page).");
  tag_entry(c, g, "CQ tag — up to four letters, empty = a plain CQ", s->contest_tag, sizeof s->contest_tag);
  sw(c, g, "No 73 after RR73", "his RR73 completes the QSO: it is logged and TX switches off without our 73 (FT Challenge rule 7.18: a third QSL is not necessary); "
                               "when he sends RR73 again, one 73 goes out; after RRR the 73 still goes out", &s->contest_no73);
  sw(c, g, "My report before RR73", "the other station rogers before my report has gone out — \"R-23\" straight after my call, or \"R KN10\" from a station that "
                                    "exchanges grids only: my R-report goes out first and his RR73 completes the QSO; RR73 follows as usual when he only "
                                    "repeats himself.  Off = RR73 at once, as WSJT-X answers", &s->contest_rpt_first);

  p = page(pd, "Radio", "radio", "network-wireless-symbolic");
  g = group(p, "TCI server", "sdr-for-linux or icom-for-linux.  Empty = the radio on this machine: its Unix socket first, then ws://127.0.0.1:40001.  "
                             "Otherwise unix:/path or ws://host:port.  Reconnect to apply.");
  entry(c, g, "Address (empty = local radio)", s->tci_server, sizeof s->tci_server);
  sw(c, g, "Connect at start", NULL, &s->connect_at_start);
  g = group(p, "Transmit", "FTX keys the radio with trx over TCI and streams the FT8/FT4 audio (48 kHz) as the TX source.");
  spin(c, g, "TX audio level", "% of full scale; the radio's drive sets the power", 10, 100, 5, 0, &s->tx_level_pct, NULL);
  sw(c, g, "Check the mode before keying", "refuse to transmit unless the radio reports DIGU or USB", &s->check_mode);

  p = page(pd, "Frequencies", "frequencies", "view-list-symbolic");
  g = group(p, "FT8", "Dial frequency in MHz for each band — the WSJT-X 3.0.2 defaults.  The band switcher in the header tunes the radio here over TCI and puts it into DIGU; switching FT8/FT4 moves to the other mode's frequency on the same band.  Empty = no working frequency on that band.");
  for (int b = 0; b < FTX_NBANDS; b++) freq_entry(c, g, ftx_bands[b].name, &s->freq_ft8[b]);
  g = group(p, "FT4", NULL);
  for (int b = 0; b < FTX_NBANDS; b++) freq_entry(c, g, ftx_bands[b].name, &s->freq_ft4[b]);
  g = group(p, "Contest FT8", "Where the band switcher goes while contest mode is on.  The defaults are the bottom of the FT Challenge's recommended sub-bands "
                              "(80, 40, 20, 15 and 10 m).  Empty = the everyday frequency above.");
  for (int b = 0; b < FTX_NBANDS; b++) freq_entry(c, g, ftx_bands[b].name, &s->contest_ft8[b]);
  g = group(p, "Contest FT4", "14.083 on 20 m, as the sponsor advises: 14.080 is the everyday FT4 frequency.");
  for (int b = 0; b < FTX_NBANDS; b++) freq_entry(c, g, ftx_bands[b].name, &s->contest_ft4[b]);

  p = page(pd, "Decoder", "decoder", "system-run-symbolic");
  g = group(p, "Decoding", "The WSJT-X 3.0.2 algorithms, ported.  Depth 3 is what jt9 -d 3 does.");
  static const char *const depth[] = { "1 — fast, BP only", "2 — subtraction, 3 passes", "3 — deep (OSD, early decodes)", NULL };
  s->depth = CLAMP(s->depth, 1, 3);
  int *depth_idx = &s->depth;   /* stored 1..3, shown 0..2 */
  {
    GtkWidget *r = adw_combo_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), "Depth");
    adw_combo_row_set_model(ADW_COMBO_ROW(r), G_LIST_MODEL(gtk_string_list_new(depth)));
    adw_combo_row_set_selected(ADW_COMBO_ROW(r), (guint)(*depth_idx - 1));
    g_object_set_data(G_OBJECT(r), "field", depth_idx);
    g_object_set_data(G_OBJECT(r), "offset", GINT_TO_POINTER(1));
    g_signal_connect(r, "notify::selected", G_CALLBACK(on_combo), c);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), r);
  }
  sw(c, g, "A-priori decoding", "use my call and the DX call to pull weak replies out of the noise; also tries the messages a station is expected to send next (a7, a8)", &s->ap);
  spin(c, g, "Lower edge", "Hz — jt9 uses 200", 100, 1000, 10, 0, &s->nfa, NULL);
  spin(c, g, "Upper edge", "Hz — jt9 uses 4000", 1000, 5000, 10, 0, &s->nfb, NULL);
  g = group(p, "Clock", "FT8 needs the computer clock within about a second of UTC.");
  spin(c, g, "Warn when mean DT exceeds", "seconds", 0.1, 2.0, 0.1, 1, NULL, &s->clock_warn_dt);
  sw(c, g, "Show DT health in the status bar", NULL, &s->show_dt_health);

  p = page(pd, "Logging", "logging", "document-save-symbolic");
  char *dir = g_build_filename(g_get_user_data_dir(), "ftx-for-linux", "ALL.TXT", NULL);
  g = group(p, "ALL.TXT", dir);
  g_free(dir);
  sw(c, g, "Write ALL.TXT", "WSJT-X compatible text log of every decode", &s->all_txt);
  g = group(p, "log-for-linux", "FTX speaks the WSJT-X UDP protocol (schema 3) log-for-linux listens to: heartbeat, status, every decode, and the finished QSO as QSO Logged + ADIF.  The logger's worked-before answers mark B4.  Changes take effect at once.");
  sw(c, g, "Send to the logger", NULL, &s->udp_enable);
  entry(c, g, "Host", s->udp_host, sizeof s->udp_host);
  spin(c, g, "Port", "WSJT-X default 2237", 1, 65535, 1, 0, &s->udp_port, NULL);
  sw(c, g, "Log the QSO automatically", "when our 73 or RR73 has gone out; Log QSO on the console logs by hand any time", &s->auto_log);
  g = group(p, "PSK Reporter", "Reports the stations FTX decodes to pskreporter.info, as WSJT-X does: your callsign, grid, the program version, the antenna text and the radio's TCI name, "
                               "and each station's call, grid, frequency, mode, SNR and time.  Off = nothing leaves this machine.");
  sw(c, g, "Spot to PSK Reporter", NULL, &s->psk_enable);
  entry(c, g, "Antenna description", s->psk_antenna, sizeof s->psk_antenna);
  sw(c, g, "Use TCP", "UDP by default, as WSJT-X", &s->psk_tcp);

  p = page(pd, "Display", "display", "preferences-desktop-display-symbolic");
  g = group(p, "Waterfall", NULL);
  const char *pal[16] = { NULL };
  int npal = MIN(ftx_waterfall_palette_count(), 15);
  for (int i = 0; i < npal; i++) pal[i] = ftx_waterfall_palette_name(i);
  s->palette = CLAMP(s->palette, 0, npal - 1);
  combo(c, g, "Palette", "the same schemes as sdr-for-linux and skimmer-for-linux", pal, &s->palette);
  spin(c, g, "Rows per second", "waterfall speed (one row = one pixel)", 1, 10, 1, 0, &s->rows_per_s, NULL);
  s->filter_op = CLAMP(s->filter_op, 0, 100);
  slider(c, g, "Filter opacity", "Rx/Tx passband overlay transparency, as in sdr-for-linux", 0, 100, &s->filter_op, "%.0f %%");
  sw(c, g, "Label decoded signals on the waterfall", NULL, &s->wf_labels);
  g = group(p, "Decode lists", NULL);
  sw(c, g, "Newest period first", "the latest decodes at the top, older periods below", &s->newest_first);
  sw(c, g, "Follow new decodes", "scroll to the newest period after every decode, even after you scrolled away", &s->follow_new);
  sw(c, g, "Highlight CQ", NULL, &s->hl_cq);
  sw(c, g, "Tag new countries", "a DXCC tag on stations whose entity is not in log-for-linux on this band and mode", &s->tag_dxcc);
  static const char *const ctry[] = { "Off", "CQ calls", "All messages", NULL };
  s->country = CLAMP(s->country, 0, 2);
  combo(c, g, "Country", "the DE station's DXCC entity after the message (cty.dat), as WSJT-X shows it; applies to new decodes", ctry, &s->country);
  spin(c, g, "Keep periods", "how many periods stay in Band activity", 1, 60, 1, 0, &s->keep_periods, NULL);
  return d;
}
