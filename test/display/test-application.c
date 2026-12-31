/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define G_LOG_DOMAIN "test-application"

#include <test-utilities.h>

#include <nautilus-application.h>
#include <nautilus-enums.h>
#include <nautilus-file-chooser.h>
#include <nautilus-global-preferences.h>
#include <nautilus-resources.h>
#include <nautilus-tag-manager.h>
#include <nautilus-window.h>

static guint
count_locations (NautilusApplication *app)
{
    guint count = 0;

    for (GList *l = nautilus_application_get_windows (app); l != NULL; l = l->next)
    {
        g_autoptr (GList) locations = nautilus_window_get_locations (l->data);

        count += g_list_length (locations);
    }

    return count;
}

static void
assert_windows_and_tabs (NautilusApplication *app,
                         guint                n_windows,
                         guint                n_tabs)
{
    g_assert_cmpuint (g_list_length (nautilus_application_get_windows (app)), ==, n_windows);

    /* Tabs have no location until it is loaded */
    ITER_CONTEXT_WHILE (count_locations (app) < n_tabs);
    g_assert_cmpuint (count_locations (app), ==, n_tabs);
}

static void
test_external_locations (void)
{
    NautilusApplication *app = NAUTILUS_APPLICATION (g_application_get_default ());
    g_autoptr (GFile) root = g_file_new_for_path (test_get_tmp_dir ());
    g_autoptr (GFile) first = g_file_get_child (root, "first");
    g_autoptr (GFile) second = g_file_get_child (root, "second");
    g_autoptr (GFile) third = g_file_get_child (root, "third");

    g_assert_true (g_file_make_directory (first, NULL, NULL));
    g_assert_true (g_file_make_directory (second, NULL, NULL));
    g_assert_true (g_file_make_directory (third, NULL, NULL));

    assert_windows_and_tabs (app, 0, 0);

    /* By default, use tabs of an existing window */
    nautilus_application_open_location (app, first, NULL, NULL);
    assert_windows_and_tabs (app, 1, 1);
    nautilus_application_open_location (app, second, NULL, NULL);
    assert_windows_and_tabs (app, 1, 2);

    g_settings_set_boolean (nautilus_preferences,
                            NAUTILUS_PREFERENCES_EXTERNAL_LOCATIONS_IN_NEW_WINDOW, TRUE);

    nautilus_application_open_location (app, third, NULL, NULL);
    assert_windows_and_tabs (app, 2, 3);

    /* Locations which are already open don't need another window */
    nautilus_application_open_location (app, first, NULL, NULL);
    assert_windows_and_tabs (app, 2, 3);

    /* Tabs requested from within our windows are not affected */
    nautilus_application_open_location_full (app, root, NAUTILUS_OPEN_FLAG_NEW_TAB, NULL, NULL);
    assert_windows_and_tabs (app, 2, 4);

    g_settings_reset (nautilus_preferences,
                      NAUTILUS_PREFERENCES_EXTERNAL_LOCATIONS_IN_NEW_WINDOW);
}

static GtkWidget *
find_widget_for_action (GtkWidget  *widget,
                        const char *action_name)
{
    if (GTK_IS_ACTIONABLE (widget) &&
        g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (widget)), action_name) == 0)
    {
        return widget;
    }

    for (GtkWidget *child = gtk_widget_get_first_child (widget);
         child != NULL;
         child = gtk_widget_get_next_sibling (child))
    {
        GtkWidget *result = find_widget_for_action (child, action_name);

        if (result != NULL)
        {
            return result;
        }
    }

    return NULL;
}

static void
test_search_everywhere_button (void)
{
    NautilusApplication *app = NAUTILUS_APPLICATION (g_application_get_default ());
    GtkWindow *windows[] =
    {
        GTK_WINDOW (g_object_new (NAUTILUS_TYPE_WINDOW, "application", app, NULL)),
        GTK_WINDOW (nautilus_file_chooser_new (NAUTILUS_MODE_OPEN_FILE)),
    };

    for (guint i = 0; i < G_N_ELEMENTS (windows); i++)
    {
        GtkWidget *button = find_widget_for_action (GTK_WIDGET (windows[i]), "slot.search-global");

        g_assert_nonnull (button);
        g_assert_false (gtk_widget_get_visible (button));

        GtkWidget *ancestor = gtk_widget_get_ancestor (button, ADW_TYPE_OVERLAY_SPLIT_VIEW);
        AdwOverlaySplitView *split_view = ADW_OVERLAY_SPLIT_VIEW (ancestor);
        double narrow_width = adw_overlay_split_view_get_max_sidebar_width (split_view);

        g_settings_set_boolean (nautilus_preferences,
                                NAUTILUS_PREFERENCES_SHOW_SEARCH_EVERYWHERE_BUTTON, TRUE);
        g_assert_true (gtk_widget_get_visible (button));
        g_assert_cmpfloat (adw_overlay_split_view_get_max_sidebar_width (split_view), >, narrow_width);

        g_settings_reset (nautilus_preferences,
                          NAUTILUS_PREFERENCES_SHOW_SEARCH_EVERYWHERE_BUTTON);
        g_assert_false (gtk_widget_get_visible (button));
        g_assert_cmpfloat (adw_overlay_split_view_get_max_sidebar_width (split_view), ==, narrow_width);

        gtk_window_destroy (windows[i]);
    }
}

int
main (int   argc,
      char *argv[])
{
    test_isolate_user_dirs ();
    g_test_init (&argc, &argv, NULL);

    if (nautilus_application_is_sandboxed ())
    {
        g_message ("application tests don't work inside a sandbox.");

        return 77;
    }

    nautilus_register_resource ();

    g_autoptr (NautilusTagManager) tag_manager = nautilus_tag_manager_new_dummy ();
    g_autoptr (GApplication) app = G_APPLICATION (nautilus_application_new ());
    g_autoptr (GError) error = NULL;

    g_application_register (app, NULL, &error);
    g_assert_no_error (error);

    g_test_add_func ("/application/external-locations",
                     test_external_locations);
    g_test_add_func ("/application/search-everywhere-button",
                     test_search_everywhere_button);

    int result = g_test_run ();

    g_application_quit (app);
    test_clear_tmp_dir ();

    return result;
}
