/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

void     nautilus_terminal_get_installed  (GStrv *ids,
                                           GStrv *names);
char *   nautilus_terminal_get_menu_label (void);
gboolean nautilus_terminal_can_open       (GFile *directory);
void     nautilus_terminal_open           (GFile     *directory,
                                           GtkWindow *window);

G_END_DECLS
