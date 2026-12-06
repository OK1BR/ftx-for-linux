/* heard.h — the grid squares of the stations heard.
 *
 * A standard message carries the sender's locator only in a CQ and in the
 * first call ("K1ABC W9XYZ EN37", or "R EN37" from a station in a grid-only
 * contest mode).  A station that answers with a report, or one the operator
 * returns to after working someone else, sends none — and the QSO would be
 * logged without a locator although it was decoded minutes earlier.  WSJT-X
 * clears its DX Grid when the DX call changes and looks only in CALL3.TXT
 * (mainwindow.cpp processMessage, lookup @ v3.0.2), hence its "ZZ00" option
 * for contests.  This table keeps, for every DE call decoded with a
 * locator, the last one it sent: nothing but what came over the air since
 * the program started.
 *
 * Copyright (C) 2026 Richard Fakenberg, OK1BR.  GPL-3.0-or-later.
 */
#ifndef FTX_HEARD_H
#define FTX_HEARD_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct FtxHeard FtxHeard;

FtxHeard   *ftx_heard_new(void);
void        ftx_heard_free(FtxHeard *h);

/* A decoded message: when it carries the DE station's 4-character locator,
 * remember it for that call (the call as sent, "G4ABC/P" is not "G4ABC").
 * A later locator replaces an earlier one.  TRUE when one was taken.  Not
 * for low-confidence decodes — the caller leaves those out. */
gboolean    ftx_heard_note(FtxHeard *h, const char *msg);

/* The locator last heard from call (exact match), or NULL. */
const char *ftx_heard_grid(const FtxHeard *h, const char *call);

guint       ftx_heard_count(const FtxHeard *h);

G_END_DECLS

#endif /* FTX_HEARD_H */
