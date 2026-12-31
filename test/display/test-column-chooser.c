/*
 * Copyright © 2026 The Files contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "test-column-chooser"

#include <nautilus-column-chooser.h>
#include <nautilus-file.h>
#include <nautilus-file-utilities.h>
#include <nautilus-global-preferences.h>
#include <nautilus-resources.h>
#include <test-utilities.h>

#include <adwaita.h>

static GtkWidget *
find_descendant (GtkWidget *widget,
                 GType      type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    {
        return widget;
    }

    for (GtkWidget *child = gtk_widget_get_first_child (widget);
         child != NULL;
         child = gtk_widget_get_next_sibling (child))
    {
        GtkWidget *found = find_descendant (child, type);

        if (found != NULL)
        {
            return found;
        }
    }

    return NULL;
}

/** Find the row at @index in the list of columns, below the immovable first one. */
static GtkWidget *
get_row (GtkWidget *chooser,
         int        index)
{
    GtkWidget *switch_row = find_descendant (chooser, ADW_TYPE_SWITCH_ROW);
    GtkWidget *list_box = gtk_widget_get_ancestor (switch_row, GTK_TYPE_LIST_BOX);
    GtkListBoxRow *row = gtk_list_box_get_row_at_index (GTK_LIST_BOX (list_box), index);

    g_assert_nonnull (row);

    return GTK_WIDGET (row);
}

static GtkEventController *
get_controller (GtkWidget *widget,
                GType      type)
{
    g_autoptr (GListModel) controllers = gtk_widget_observe_controllers (widget);

    for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
    {
        g_autoptr (GtkEventController) controller = g_list_model_get_item (controllers, i);

        if (G_TYPE_CHECK_INSTANCE_TYPE (controller, type))
        {
            return g_steal_pointer (&controller);
        }
    }

    g_assert_not_reached ();
}

static void
on_changed (GtkWidget  *chooser,
            GStrv       column_order,
            GStrv       visible_columns,
            char      **order)
{
    g_free (*order);
    *order = g_strjoinv (",", column_order);
}

/** Drag the row at index 2 down by one, then drop it if @drop, and cancel the drag. */
static void
drag_row (GtkWidget *chooser,
          gboolean   drop)
{
    GtkWidget *row = get_row (chooser, 2);
    g_autoptr (GtkEventController) source = get_controller (row, GTK_TYPE_DRAG_SOURCE);
    g_autoptr (GdkContentProvider) content = NULL;
    gboolean handled = FALSE;

    g_signal_emit_by_name (source, "prepare", 0.0, 0.0, &content);
    g_assert_nonnull (content);

    /* The pointer can't be simulated, so move the row with its menu instead. */
    gtk_menu_button_popup (GTK_MENU_BUTTON (find_descendant (row, GTK_TYPE_MENU_BUTTON)));
    gtk_widget_activate_action (row, "column-chooser.move-down", NULL);

    if (drop)
    {
        g_autoptr (GtkEventController) target = get_controller (get_row (chooser, 3),
                                                                GTK_TYPE_DROP_TARGET);
        g_auto (GValue) value = G_VALUE_INIT;

        g_value_init (&value, G_TYPE_OBJECT);
        g_signal_emit_by_name (target, "drop", &value, 0.0, 0.0, &handled);
        g_assert_true (handled);
    }

    g_signal_emit_by_name (source, "drag-cancel", NULL, GDK_DRAG_CANCEL_ERROR, &handled);
}

static void
test_column_chooser_drag (void)
{
    g_autoptr (NautilusFile) file = nautilus_file_get_by_uri ("file:///");
    g_autoptr (GtkWindow) window = g_object_ref_sink (GTK_WINDOW (adw_window_new ()));
    GtkWidget *chooser = nautilus_column_chooser_new (file);
    g_autofree char *order = NULL;

    adw_window_set_content (ADW_WINDOW (window), adw_bin_new ());
    gtk_window_present (window);
    adw_dialog_present (ADW_DIALOG (chooser), GTK_WIDGET (window));
    g_signal_connect (chooser, "changed", G_CALLBACK (on_changed), &order);

    g_test_message ("A cancelled drag restores the order");
    drag_row (chooser, FALSE);
    g_assert_true (g_str_has_prefix (order, "name,size,type,owner,"));

    g_test_message ("A dropped column stays, even if the drag is reported as cancelled");
    drag_row (chooser, TRUE);
    g_assert_true (g_str_has_prefix (order, "name,size,owner,type,"));

    g_test_message ("The next drag can be cancelled again");
    drag_row (chooser, FALSE);
    g_assert_true (g_str_has_prefix (order, "name,size,owner,type,"));

    adw_dialog_force_close (ADW_DIALOG (chooser));
    gtk_window_destroy (window);
}

int
main (int   argc,
      char *argv[])
{
    gtk_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    nautilus_ensure_extension_points ();
    nautilus_register_resource ();
    nautilus_global_preferences_init ();
    g_test_set_nonfatal_assertions ();

    g_test_add_func ("/column-chooser/drag", test_column_chooser_drag);

    return g_test_run ();
}
