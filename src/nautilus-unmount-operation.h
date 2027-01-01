/*
 * Copyright © 2027 The Files contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <gtk/gtk.h>

GMountOperation *
nautilus_unmount_operation_new (GtkWindow *parent);
void
nautilus_unmount_operation_add_mount (GMountOperation *operation,
                                      GMount          *mount);
void
nautilus_unmount_operation_add_drive (GMountOperation *operation,
                                      GDrive          *drive);
