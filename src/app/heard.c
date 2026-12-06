/* heard.c — see heard.h.  Copyright (C) 2026 Richard Fakenberg, OK1BR.
 * GPL-3.0-or-later. */
#include "heard.h"

#include <string.h>

#include "messages.h"

struct FtxHeard {
  GHashTable *grid;   /* DE call → locator, both owned */
};

FtxHeard *ftx_heard_new(void)
{
  FtxHeard *h = g_new0(FtxHeard, 1);
  h->grid = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  return h;
}

void ftx_heard_free(FtxHeard *h)
{
  if (!h) return;
  g_hash_table_unref(h->grid);
  g_free(h);
}

gboolean ftx_heard_note(FtxHeard *h, const char *msg)
{
  if (!h || !msg) return FALSE;
  char call[16], grid[8];
  ftx_msg_de_call_and_grid(msg, call, grid);
  /* the grid position also holds reports, RRR, RR73 and 73; a message
   * carries four characters, never six */
  if (strlen(grid) != 4 || !ftx_msg_is_grid(grid) || !ftx_msg_is_callsign(call)) return FALSE;
  g_hash_table_replace(h->grid, g_strdup(call), g_strdup(grid));
  return TRUE;
}

const char *ftx_heard_grid(const FtxHeard *h, const char *call)
{
  if (!h || !call || !call[0]) return NULL;
  return g_hash_table_lookup(h->grid, call);
}

guint ftx_heard_count(const FtxHeard *h)
{
  return h ? g_hash_table_size(h->grid) : 0;
}
