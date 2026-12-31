/*
 * SPDX-FileCopyrightText: 2026 Khalid Abu Shawarib <kas@gnome.org>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define G_LOG_DOMAIN "test-window-slot"

#include <test-utilities.h>

#include <nautilus-application.h>
#include <nautilus-enums.h>
#include <nautilus-file.h>
#include <nautilus-files-view.h>
#include <nautilus-file-utilities.h>
#include <nautilus-global-preferences.h>
#include <nautilus-network-view.h>
#include <nautilus-resources.h>
#include <nautilus-scheme.h>
#include <nautilus-tag-manager.h>
#include <nautilus-view-model.h>
#include <nautilus-window-slot.h>

static void
test_open_regular_file_location (void)
{
    g_autoptr (NautilusWindowSlot) slot = nautilus_window_slot_new (NAUTILUS_MODE_BROWSE);
    g_autofree gchar *path = g_build_filename (test_get_tmp_dir (),
                                               "regular-file.txt",
                                               NULL);
    g_autoptr (GFile) file_location = g_file_new_for_path (path);
    g_autoptr (GFile) dir_location = g_file_new_for_path (test_get_tmp_dir ());
    g_autoptr (GError) error = NULL;

    g_assert_true (g_file_set_contents (path, "test", -1, &error));
    g_assert_no_error (error);

    /* Deliberately keep no NautilusFile reference for file_location */
    nautilus_window_slot_open_location_full (slot, file_location, NULL);

    /* Wait for the view to load. */
    ITER_CONTEXT_WHILE (nautilus_window_slot_get_current_view (slot) == NULL);

    NautilusFilesView *view = nautilus_window_slot_get_current_view (slot);

    ITER_CONTEXT_WHILE (nautilus_files_view_get_loading (view));

    GFile *view_location = nautilus_window_slot_get_location (slot);
    NautilusViewModel *model = nautilus_files_view_get_private_model (view);
    g_autoptr (NautilusFile) selected_file = nautilus_file_get_existing (file_location);
    NautilusViewItem *selected_item = nautilus_view_model_get_item_for_file (model, selected_file);
    g_autoptr (GtkBitset) selection = gtk_selection_model_get_selection (GTK_SELECTION_MODEL (model));

    /* Opening a file location is supposed to reveal the file in its parent
     * directory instead of opening the file itself. */
    g_assert_true (g_file_equal (view_location, dir_location));
    g_assert_nonnull (selected_item);
    g_assert_cmpint (g_list_model_get_n_items (G_LIST_MODEL (model)), ==, 1);
    g_assert_cmpint (gtk_bitset_get_size (selection), ==, 1);

    test_clear_tmp_dir ();
}

static void
wait_for_location (NautilusWindowSlot *slot,
                   GFile              *location)
{
    ITER_CONTEXT_WHILE (nautilus_window_slot_get_location (slot) == NULL ||
                        !g_file_equal (nautilus_window_slot_get_location (slot), location));
}

static void
test_starred_location_disabled (void)
{
    g_autoptr (NautilusWindowSlot) slot = nautilus_window_slot_new (NAUTILUS_MODE_BROWSE);
    g_autoptr (GFile) starred_location = g_file_new_for_uri (SCHEME_STARRED ":///");
    g_autoptr (GFile) home_location = g_file_new_for_path (g_get_home_dir ());

    nautilus_window_slot_open_location_full (slot, starred_location, NULL);
    wait_for_location (slot, starred_location);

    /* Disabling starred files leaves the location */
    g_settings_set_boolean (nautilus_preferences, NAUTILUS_PREFERENCES_STARRED_ENABLED, FALSE);
    wait_for_location (slot, home_location);

    /* It can't be opened while disabled */
    g_autoptr (NautilusWindowSlot) new_slot = nautilus_window_slot_new (NAUTILUS_MODE_BROWSE);
    nautilus_window_slot_open_location_full (new_slot, starred_location, NULL);
    wait_for_location (new_slot, home_location);

    g_settings_reset (nautilus_preferences, NAUTILUS_PREFERENCES_STARRED_ENABLED);
}

static gboolean
has_descendant_of_type (GtkWidget *widget,
                        GType      type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    {
        return TRUE;
    }

    for (GtkWidget *child = gtk_widget_get_first_child (widget);
         child != NULL;
         child = gtk_widget_get_next_sibling (child))
    {
        if (has_descendant_of_type (child, type))
        {
            return TRUE;
        }
    }

    return FALSE;
}

static void
open_and_check_view_contents (NautilusWindowSlot *slot,
                              GFile              *location,
                              NautilusFile       *regular_file)
{
    NautilusFilesView *view = nautilus_window_slot_get_current_view (slot);
    NautilusViewModel *model = nautilus_files_view_get_private_model (view);
    gboolean loaded = FALSE;

    nautilus_window_slot_open_location_full (slot, location, NULL);

    while (!loaded)
    {
        gboolean is_network_view = has_descendant_of_type (GTK_WIDGET (view), NAUTILUS_TYPE_NETWORK_VIEW);
        gboolean has_regular_file = nautilus_view_model_get_item_for_file (model, regular_file) != NULL;
        guint n_items = g_list_model_get_n_items (G_LIST_MODEL (model));

        /* Neither view may show the contents of the other one, not even while
         * the new location is still loading. */
        if (is_network_view)
        {
            g_assert_false (has_regular_file);
        }
        else
        {
            g_assert_true (has_regular_file || n_items == 0);
        }

        loaded = g_file_equal (nautilus_window_slot_get_location (slot), location) &&
                 !nautilus_files_view_get_loading (view);

        if (!loaded)
        {
            g_main_context_iteration (NULL, TRUE);
        }
    }
}

static void
test_network_view_transition (void)
{
    g_autoptr (NautilusWindowSlot) slot = nautilus_window_slot_new (NAUTILUS_MODE_BROWSE);
    g_autoptr (GFile) network_location = g_file_new_for_uri (SCHEME_NETWORK_VIEW ":///");
    g_autoptr (GFile) dir_location = g_file_new_for_path (test_get_tmp_dir ());
    g_autoptr (GFile) file_location = g_file_get_child (dir_location, "regular-file.txt");
    g_autoptr (NautilusFile) file = nautilus_file_get (file_location);
    g_autoptr (GError) error = NULL;

    g_assert_true (g_file_set_contents (g_file_peek_path (file_location), "test", -1, &error));
    g_assert_no_error (error);

    nautilus_window_slot_open_location_full (slot, dir_location, NULL);
    wait_for_location (slot, dir_location);

    NautilusFilesView *view = nautilus_window_slot_get_current_view (slot);

    ITER_CONTEXT_WHILE (nautilus_files_view_get_loading (view));

    open_and_check_view_contents (slot, network_location, file);
    g_assert_cmpuint (nautilus_files_view_get_view_id (view), ==, NAUTILUS_VIEW_NETWORK_ID);
    g_assert_true (has_descendant_of_type (GTK_WIDGET (view), NAUTILUS_TYPE_NETWORK_VIEW));

    open_and_check_view_contents (slot, dir_location, file);
    g_assert_cmpuint (nautilus_files_view_get_view_id (view), !=, NAUTILUS_VIEW_NETWORK_ID);
    g_assert_false (has_descendant_of_type (GTK_WIDGET (view), NAUTILUS_TYPE_NETWORK_VIEW));

    test_clear_tmp_dir ();
}

int
main (int   argc,
      char *argv[])
{
    g_autoptr (NautilusTagManager) tag_manager = NULL;
    g_autoptr (NautilusApplication) app = NULL;

    test_isolate_user_dirs ();
    gtk_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);

    if (nautilus_application_is_sandboxed ())
    {
        g_message ("window slot tests don't work inside a sandbox.");

        return 77;
    }

    nautilus_register_resource ();
    nautilus_ensure_extension_points ();
    nautilus_global_preferences_init ();
    tag_manager = nautilus_tag_manager_new_dummy ();
    test_init_config_dir ();

    app = nautilus_application_new ();

    g_test_add_func ("/window-slot/open-file-location",
                     test_open_regular_file_location);
    g_test_add_func ("/window-slot/starred-location-disabled",
                     test_starred_location_disabled);
    g_test_add_func ("/window-slot/network-view-transition",
                     test_network_view_transition);

    return g_test_run ();
}
