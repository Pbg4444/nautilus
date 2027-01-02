#define G_LOG_DOMAIN "test-sidebar"

#include <nautilus-application.h>
#include <nautilus-bookmark-list.h>
#include <nautilus-file-utilities.h>
#include <nautilus-global-preferences.h>
#include <nautilus-resources.h>
#include <nautilus-sidebar.h>
#include <nautilus-sidebar-row.h>
#include <nautilus-scheme.h>
#include <nautilus-tag-manager.h>

#include <test-utilities.h>

#include <glib.h>
#include <gtk/gtk.h>

/* A mount at any location */

#define TEST_TYPE_MOUNT (test_mount_get_type ())
G_DECLARE_FINAL_TYPE (TestMount, test_mount, TEST, MOUNT, GObject)

struct _TestMount
{
    GObject parent_instance;
    GFile *root;
};

static GFile *
test_mount_get_root (GMount *mount)
{
    return g_object_ref (TEST_MOUNT (mount)->root);
}

static char *
test_mount_get_name (GMount *mount)
{
    return g_file_get_uri (TEST_MOUNT (mount)->root);
}

static GIcon *
test_mount_get_icon (GMount *mount)
{
    return g_themed_icon_new ("folder-remote-symbolic");
}

static GVolume *
test_mount_get_volume (GMount *mount)
{
    return NULL;
}

static gboolean
test_mount_can_unmount (GMount *mount)
{
    return TRUE;
}

static gboolean
test_mount_can_eject (GMount *mount)
{
    return FALSE;
}

static void
test_mount_iface_init (GMountIface *iface)
{
    iface->get_root = test_mount_get_root;
    iface->get_name = test_mount_get_name;
    iface->get_icon = test_mount_get_icon;
    iface->get_symbolic_icon = test_mount_get_icon;
    iface->get_volume = test_mount_get_volume;
    iface->can_unmount = test_mount_can_unmount;
    iface->can_eject = test_mount_can_eject;
}

G_DEFINE_FINAL_TYPE_WITH_CODE (TestMount, test_mount, G_TYPE_OBJECT,
                               G_IMPLEMENT_INTERFACE (G_TYPE_MOUNT, test_mount_iface_init))

static void
test_mount_finalize (GObject *object)
{
    g_clear_object (&TEST_MOUNT (object)->root);
    G_OBJECT_CLASS (test_mount_parent_class)->finalize (object);
}

static void
test_mount_class_init (TestMountClass *klass)
{
    G_OBJECT_CLASS (klass)->finalize = test_mount_finalize;
}

static void
test_mount_init (TestMount *self)
{
}

/* A volume monitor with the mounts added by the tests */

#define TEST_TYPE_VOLUME_MONITOR (test_volume_monitor_get_type ())
G_DECLARE_FINAL_TYPE (TestVolumeMonitor, test_volume_monitor, TEST, VOLUME_MONITOR, GVolumeMonitor)

struct _TestVolumeMonitor
{
    GVolumeMonitor parent_instance;
};

G_DEFINE_FINAL_TYPE (TestVolumeMonitor, test_volume_monitor, G_TYPE_VOLUME_MONITOR)

static TestVolumeMonitor *test_volume_monitor = NULL;
static GList *test_mounts = NULL;

static GList *
test_volume_monitor_get_mounts (GVolumeMonitor *monitor)
{
    return g_list_copy_deep (test_mounts, (GCopyFunc) g_object_ref, NULL);
}

static GList *
test_volume_monitor_get_nothing (GVolumeMonitor *monitor)
{
    return NULL;
}

static gboolean
test_volume_monitor_is_supported (void)
{
    return TRUE;
}

static void
test_volume_monitor_class_init (TestVolumeMonitorClass *klass)
{
    GVolumeMonitorClass *monitor_class = G_VOLUME_MONITOR_CLASS (klass);

    monitor_class->is_supported = test_volume_monitor_is_supported;
    monitor_class->get_connected_drives = test_volume_monitor_get_nothing;
    monitor_class->get_volumes = test_volume_monitor_get_nothing;
    monitor_class->get_mounts = test_volume_monitor_get_mounts;
}

static void
test_volume_monitor_init (TestVolumeMonitor *self)
{
    test_volume_monitor = self;
}

static GMount *
add_mount (const char *uri)
{
    TestMount *mount = g_object_new (TEST_TYPE_MOUNT, NULL);

    mount->root = g_file_new_for_uri (uri);
    test_mounts = g_list_append (test_mounts, mount);
    g_signal_emit_by_name (test_volume_monitor, "mount-added", mount);

    return G_MOUNT (mount);
}

static void
remove_mount (GMount *mount)
{
    test_mounts = g_list_remove (test_mounts, mount);
    g_signal_emit_by_name (test_volume_monitor, "mount-removed", mount);
    g_object_unref (mount);
}

static void
collect_mount_rows (GtkWidget *widget,
                    GMount    *mount,
                    GString   *rows)
{
    if (NAUTILUS_IS_SIDEBAR_ROW (widget))
    {
        if (nautilus_sidebar_row_get_device (NAUTILUS_SIDEBAR_ROW (widget))->mount == mount)
        {
            g_autofree char *uri = NULL;
            NautilusSidebarRowType type;
            gboolean ejectable;

            g_object_get (widget,
                          "uri", &uri, "place-type", &type, "ejectable", &ejectable,
                          NULL);
            g_assert_true (ejectable);
            g_string_append_printf (rows, "%s%s ",
                                    type == NAUTILUS_SIDEBAR_ROW_BOOKMARK ? "bookmark:" : "",
                                    uri);
        }

        return;
    }

    for (GtkWidget *child = gtk_widget_get_first_child (widget);
         child != NULL;
         child = gtk_widget_get_next_sibling (child))
    {
        collect_mount_rows (child, mount, rows);
    }
}

/* Checks which rows have the eject button of the mount */
static void
assert_mount_rows (NautilusSidebar *sidebar,
                   GMount          *mount,
                   const char      *expected)
{
    g_autoptr (GString) rows = g_string_new (NULL);

    collect_mount_rows (GTK_WIDGET (sidebar), mount, rows);
    g_assert_cmpstr (g_strchomp (rows->str), ==, expected);
}

static void
test_sidebar_eject_button_on_bookmarks (void)
{
    NautilusApplication *app = NAUTILUS_APPLICATION (g_application_get_default ());
    NautilusBookmarkList *bookmarks = nautilus_application_get_bookmarks (app);
    g_autoptr (GFile) folder = g_file_new_for_uri ("sftp://server/share/folder");
    g_autoptr (GFile) nested_folder = g_file_new_for_uri ("sftp://server/share/nested/folder");
    g_autoptr (NautilusSidebar) sidebar = g_object_ref_sink (NAUTILUS_PLACES_SIDEBAR (nautilus_sidebar_new ()));

    nautilus_bookmark_list_add (bookmarks, folder, -1);
    nautilus_bookmark_list_add (bookmarks, nested_folder, -1);

    GMount *mount = add_mount ("sftp://server/share");
    GMount *similar_mount = add_mount ("sftp://server/share/fold");

    assert_mount_rows (sidebar, mount,
                       "bookmark:sftp://server/share/folder bookmark:sftp://server/share/nested/folder");
    assert_mount_rows (sidebar, similar_mount, "sftp://server/share/fold");

    /* The innermost mount is the one of the bookmark */
    GMount *nested_mount = add_mount ("sftp://server/share/nested");

    assert_mount_rows (sidebar, mount, "bookmark:sftp://server/share/folder");
    assert_mount_rows (sidebar, nested_mount, "bookmark:sftp://server/share/nested/folder");

    g_settings_set_boolean (nautilus_preferences, NAUTILUS_PREFERENCES_EJECT_BUTTON_ON_BOOKMARKS, FALSE);
    assert_mount_rows (sidebar, mount, "sftp://server/share");
    assert_mount_rows (sidebar, nested_mount, "sftp://server/share/nested");

    g_settings_reset (nautilus_preferences, NAUTILUS_PREFERENCES_EJECT_BUTTON_ON_BOOKMARKS);
    assert_mount_rows (sidebar, mount, "bookmark:sftp://server/share/folder");

    /* A mount is never left without a row */
    nautilus_bookmark_list_remove (bookmarks, folder);
    assert_mount_rows (sidebar, mount, "sftp://server/share");

    remove_mount (nested_mount);
    assert_mount_rows (sidebar, mount, "bookmark:sftp://server/share/nested/folder");

    remove_mount (mount);
    remove_mount (similar_mount);

    /* The bookmark stays when its mount is gone */
    nautilus_sidebar_set_location (sidebar, nested_folder);

    g_autoptr (GFile) bookmark_location = nautilus_sidebar_get_location (sidebar);
    g_assert_nonnull (bookmark_location);

    nautilus_bookmark_list_remove (bookmarks, nested_folder);
}

static void
test_sidebar_set_location (void)
{
    g_autoptr (NautilusSidebar) sidebar = NAUTILUS_PLACES_SIDEBAR (nautilus_sidebar_new ());
    g_autoptr (GFile) home_location = g_file_new_for_path (g_get_home_dir ());

    /* Need to sink the object */
    g_object_ref_sink (sidebar);

    nautilus_sidebar_set_location (sidebar, home_location);

    g_autoptr (GFile) view_location = nautilus_sidebar_get_location (sidebar);

    /* Only locations on the sidebar will return non-null */
    g_assert_true (g_file_equal (view_location, home_location));
}

static void
test_sidebar_starred_enabled (void)
{
    g_autoptr (NautilusSidebar) sidebar = g_object_ref_sink (NAUTILUS_PLACES_SIDEBAR (nautilus_sidebar_new ()));
    g_autoptr (GFile) starred_location = g_file_new_for_uri (SCHEME_STARRED ":///");
    g_autoptr (GFile) home_location = g_file_new_for_path (g_get_home_dir ());
    NautilusTagManager *tag_manager = nautilus_tag_manager_get ();

    nautilus_sidebar_set_location (sidebar, starred_location);

    g_autoptr (GFile) enabled_location = nautilus_sidebar_get_location (sidebar);
    g_assert_nonnull (enabled_location);
    g_assert_true (nautilus_tag_manager_can_star_contents (tag_manager, home_location));

    g_settings_set_boolean (nautilus_preferences, NAUTILUS_PREFERENCES_STARRED_ENABLED, FALSE);
    nautilus_sidebar_set_location (sidebar, starred_location);

    g_autoptr (GFile) disabled_location = nautilus_sidebar_get_location (sidebar);
    g_assert_null (disabled_location);
    g_assert_false (nautilus_tag_manager_can_star_contents (tag_manager, home_location));

    g_settings_reset (nautilus_preferences, NAUTILUS_PREFERENCES_STARRED_ENABLED);
    nautilus_sidebar_set_location (sidebar, starred_location);

    g_autoptr (GFile) reenabled_location = nautilus_sidebar_get_location (sidebar);
    g_assert_nonnull (reenabled_location);
    g_assert_true (nautilus_tag_manager_can_star_contents (tag_manager, home_location));
}

int
main (int   argc,
      char *argv[])
{
    g_autoptr (NautilusTagManager) tag_manager = NULL;

    test_isolate_user_dirs ();
    gtk_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);

    nautilus_register_resource ();
    nautilus_ensure_extension_points ();
    nautilus_global_preferences_init ();
    tag_manager = nautilus_tag_manager_new_dummy ();
    test_init_config_dir ();
    g_io_extension_point_implement (G_VOLUME_MONITOR_EXTENSION_POINT_NAME,
                                    TEST_TYPE_VOLUME_MONITOR, "test", 0);

    g_autoptr (NautilusApplication) app = nautilus_application_new ();

    g_test_add_func ("/sidebar/set_location",
                     test_sidebar_set_location);
    g_test_add_func ("/sidebar/eject-button-on-bookmarks",
                     test_sidebar_eject_button_on_bookmarks);
    g_test_add_func ("/sidebar/starred-enabled",
                     test_sidebar_starred_enabled);

    return g_test_run ();
}
