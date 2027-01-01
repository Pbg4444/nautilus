/*
 * Copyright © 2027 The Files contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "test-unmount-operation"

#include <nautilus-unmount-operation.h>

#include <nautilus-application.h>
#include <nautilus-file-conflict-dialog.h>
#include <nautilus-file-operations.h>
#include <nautilus-file-undo-manager.h>
#include <nautilus-file-utilities.h>
#include <nautilus-progress-info.h>
#include <nautilus-progress-info-manager.h>
#include <nautilus-resources.h>
#include <nautilus-tag-manager.h>
#include <test-utilities.h>

#include <adwaita.h>
#include <glib/gstdio.h>

static const char *choices[] = { "Unmount Anyway", "Cancel", NULL };

/* A mount at any folder */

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

static void
test_mount_iface_init (GMountIface *iface)
{
    iface->get_root = test_mount_get_root;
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

typedef struct
{
    AdwWindow *window;
    GMountOperation *operation;
    guint n_replies;
    GMountOperationResult result;
} Fixture;

static void
on_reply (GMountOperation       *operation,
          GMountOperationResult  result,
          gpointer               user_data)
{
    Fixture *fixture = user_data;

    fixture->n_replies += 1;
    fixture->result = result;
}

static void
fixture_set_up (Fixture       *fixture,
                gconstpointer  user_data)
{
    fixture->window = ADW_WINDOW (g_object_ref_sink (adw_window_new ()));
    adw_window_set_content (fixture->window, adw_bin_new ());
    gtk_window_present (GTK_WINDOW (fixture->window));

    fixture->operation = nautilus_unmount_operation_new (GTK_WINDOW (fixture->window));
    g_signal_connect (fixture->operation, "reply", G_CALLBACK (on_reply), fixture);
}

static void
fixture_tear_down (Fixture       *fixture,
                   gconstpointer  user_data)
{
    /* Nothing may keep the operation alive after its dialog is gone. */
    g_object_add_weak_pointer (G_OBJECT (fixture->operation), (gpointer *) &fixture->operation);
    g_object_unref (fixture->operation);
    gtk_window_destroy (GTK_WINDOW (fixture->window));
    g_clear_object (&fixture->window);

    while (fixture->operation != NULL)
    {
        g_main_context_iteration (NULL, TRUE);
    }
}

static AdwAlertDialog *
show_processes (Fixture *fixture)
{
    g_autoptr (GArray) processes = g_array_new (FALSE, FALSE, sizeof (GPid));
    GPid pid = getpid ();

    g_array_append_val (processes, pid);
    g_signal_emit_by_name (fixture->operation, "show-processes",
                           "Volume is busy\nIt is in use.", processes, choices);

    AdwDialog *dialog = adw_window_get_visible_dialog (fixture->window);

    g_assert_true (ADW_IS_ALERT_DIALOG (dialog));
    g_assert_cmpuint (fixture->n_replies, ==, 0);

    return ADW_ALERT_DIALOG (dialog);
}

static void
test_dialog (Fixture       *fixture,
             gconstpointer  user_data)
{
    AdwAlertDialog *dialog = show_processes (fixture);
    GtkWidget *list_box = adw_alert_dialog_get_extra_child (dialog);

    g_assert_cmpstr (adw_alert_dialog_get_heading (dialog), ==, "Volume is busy");
    g_assert_cmpstr (adw_alert_dialog_get_body (dialog), ==, "It is in use.");
    g_assert_cmpstr (adw_alert_dialog_get_response_label (dialog, "0"), ==, choices[0]);
    g_assert_cmpstr (adw_alert_dialog_get_response_label (dialog, "1"), ==, choices[1]);
    g_assert_nonnull (gtk_list_box_get_row_at_index (GTK_LIST_BOX (list_box), 0));

    /* The list is updated in the same dialog, and without duplicates. */
    g_assert_true (show_processes (fixture) == dialog);
    g_assert_null (gtk_list_box_get_row_at_index (GTK_LIST_BOX (list_box), 1));
}

static void
choose (AdwAlertDialog *dialog,
        int             choice)
{
    g_autofree char *response = g_strdup_printf ("%d", choice);

    /* This is what its buttons do. */
    g_signal_emit_by_name (dialog, "response", response);
    adw_dialog_force_close (ADW_DIALOG (dialog));
}

static void
test_choice (Fixture       *fixture,
             gconstpointer  user_data)
{
    AdwAlertDialog *dialog = show_processes (fixture);
    int choice = GPOINTER_TO_INT (user_data);

    choose (dialog, choice);

    g_assert_cmpuint (fixture->n_replies, ==, 1);
    g_assert_cmpint (fixture->result, ==, G_MOUNT_OPERATION_HANDLED);
    g_assert_cmpint (g_mount_operation_get_choice (fixture->operation), ==, choice);
}

static void
test_close (Fixture       *fixture,
            gconstpointer  user_data)
{
    AdwAlertDialog *dialog = show_processes (fixture);

    adw_dialog_close (ADW_DIALOG (dialog));

    g_assert_cmpuint (fixture->n_replies, ==, 1);
    g_assert_cmpint (fixture->result, ==, G_MOUNT_OPERATION_ABORTED);
}

static void
test_close_window (Fixture       *fixture,
                   gconstpointer  user_data)
{
    show_processes (fixture);

    gtk_window_destroy (GTK_WINDOW (fixture->window));

    g_assert_cmpuint (fixture->n_replies, ==, 1);
    g_assert_cmpint (fixture->result, ==, G_MOUNT_OPERATION_ABORTED);
}

static void
test_aborted (Fixture       *fixture,
              gconstpointer  user_data)
{
    show_processes (fixture);

    /* E.g. the volume isn't busy anymore, or it was unplugged. */
    g_signal_emit_by_name (fixture->operation, "aborted");

    g_assert_null (adw_window_get_visible_dialog (fixture->window));
    g_assert_cmpuint (fixture->n_replies, ==, 0);
}

/* File operations. The files are in a folder, next to the one of the mount:
 *
 *   parent/mount/file
 *   parent/mount/folder/file
 *   parent/home/file
 *   parent/home/document
 *   parent/home/other/
 *   parent/home/link -> ../mount/folder
 */

typedef struct
{
    const char *source;
    /* or NULL for deleting the source */
    const char *destination;
    gboolean uses_mount;
} OperationData;

static const OperationData operations[] =
{
    { "mount/file", "home/other", TRUE },
    { "mount", "home/other", TRUE },
    { "home/document", "mount", TRUE },
    { "home/other", "mount/folder", TRUE },
    { "home/other", "home/link", TRUE },
    { "home/link/file", "home/other", TRUE },
    { "mount/file", NULL, TRUE },
    { "home/document", "home/other", FALSE },
    { "home/link", "home/other", FALSE },
    { "home/document", NULL, FALSE },
};

static void
make_file (const char *parent,
           const char *name)
{
    g_autofree char *path = g_build_filename (parent, name, NULL);
    g_autofree char *folder = g_path_get_dirname (path);

    g_assert_no_errno (g_mkdir_with_parents (folder, 0700));
    g_assert_true (g_file_set_contents (path, name, -1, NULL));
}

static GFile *
set_up_files (Fixture *fixture)
{
    g_autofree char *parent = g_dir_make_tmp ("unmount-XXXXXX", NULL);
    g_autofree char *other = g_build_filename (parent, "home", "other", NULL);
    g_autofree char *link = g_build_filename (parent, "home", "link", NULL);

    make_file (parent, "mount/file");
    make_file (parent, "mount/folder/file");
    make_file (parent, "home/file");
    make_file (parent, "home/document");
    g_assert_no_errno (g_mkdir (other, 0700));
    g_assert_no_errno (symlink ("../mount/folder", link));

    g_autoptr (TestMount) mount = g_object_new (TEST_TYPE_MOUNT, NULL);

    mount->root = g_file_new_build_filename (parent, "mount", NULL);
    nautilus_unmount_operation_add_mount (fixture->operation, G_MOUNT (mount));

    return g_file_new_for_path (parent);
}

typedef struct
{
    Fixture *fixture;
    gboolean done;
    gboolean done_before_reply;
    gboolean success;
} OperationResult;

static void
operation_done (OperationResult *result,
                gboolean         success)
{
    result->done = TRUE;
    result->done_before_reply = result->fixture->n_replies == 0;
    result->success = success;
}

static void
on_copy_done (GHashTable *debuting_uris,
              gboolean    success,
              gpointer    user_data)
{
    operation_done (user_data, success);
}

static void
on_delete_done (GHashTable *debuting_uris,
                gboolean    user_cancel,
                gpointer    user_data)
{
    operation_done (user_data, !user_cancel);
}

static void
start_operation (GFile               *parent,
                 const OperationData *data,
                 OperationResult     *result)
{
    g_autoptr (GFile) source = g_file_resolve_relative_path (parent, data->source);
    GList *files = &(GList) { .data = source };

    if (data->destination == NULL)
    {
        nautilus_file_operations_delete_async (files, NULL, NULL, on_delete_done, result);
        return;
    }

    g_autoptr (GFile) destination = g_file_resolve_relative_path (parent, data->destination);

    nautilus_file_operations_copy_async (files, destination, NULL, NULL, on_copy_done, result);
}

static void
test_cancel_operations (Fixture       *fixture,
                        gconstpointer  user_data)
{
    gboolean force = GPOINTER_TO_INT (user_data);

    for (guint i = 0; i < G_N_ELEMENTS (operations); i++)
    {
        const OperationData *data = &operations[i];
        gboolean should_cancel = force && data->uses_mount;
        g_autoptr (GFile) parent = set_up_files (fixture);
        g_autoptr (NautilusProgressInfoManager) manager =
            nautilus_progress_info_manager_dup_singleton ();
        OperationResult result = { .fixture = fixture };
        AdwAlertDialog *dialog = show_processes (fixture);

        g_test_message ("%s -> %s", data->source, data->destination);

        /* It can't finish before the main loop runs again. */
        start_operation (parent, data, &result);

        g_autoptr (NautilusProgressInfo) info =
            g_object_ref (nautilus_progress_info_manager_get_all_infos (manager)->data);

        choose (dialog, force ? 0 : 1);

        g_assert_cmpint (nautilus_progress_info_get_is_cancelled (info), ==, should_cancel);
        g_assert_cmpuint (fixture->n_replies, ==, should_cancel ? 0 : 1);

        ITER_CONTEXT_WHILE (!result.done || fixture->n_replies == 0);

        g_assert_cmpint (result.done_before_reply, ==, should_cancel);
        g_assert_cmpuint (fixture->n_replies, ==, 1);
        g_assert_cmpint (fixture->result, ==, G_MOUNT_OPERATION_HANDLED);
        g_assert_cmpint (nautilus_progress_info_get_is_cancelled (info), ==, should_cancel);

        fixture->n_replies = 0;
    }
}

static GtkWindow *
find_conflict_dialog (void)
{
    GListModel *toplevels = gtk_window_get_toplevels ();

    for (guint i = 0; i < g_list_model_get_n_items (toplevels); i++)
    {
        g_autoptr (GtkWindow) window = g_list_model_get_item (toplevels, i);

        if (NAUTILUS_IS_FILE_CONFLICT_DIALOG (window))
        {
            return window;
        }
    }

    return NULL;
}

static void
test_cancel_conflict (Fixture       *fixture,
                      gconstpointer  user_data)
{
    gboolean abort = GPOINTER_TO_INT (user_data);
    g_autoptr (GFile) parent = set_up_files (fixture);
    OperationResult result = { .fixture = fixture };
    AdwAlertDialog *dialog = show_processes (fixture);

    start_operation (parent, &(OperationData) { "home/file", "mount", TRUE }, &result);

    while (find_conflict_dialog () == NULL)
    {
        g_main_context_iteration (NULL, TRUE);
    }

    choose (dialog, 0);

    /* It's still busy, but the choice is already made. */
    g_signal_emit_by_name (fixture->operation, "show-processes",
                           "Volume is busy\nIt is in use.", NULL, choices);
    g_assert_null (adw_window_get_visible_dialog (fixture->window));
    g_assert_cmpuint (fixture->n_replies, ==, 0);

    if (abort)
    {
        g_signal_emit_by_name (fixture->operation, "aborted");
    }

    while (!result.done || (!abort && fixture->n_replies == 0))
    {
        g_main_context_iteration (NULL, TRUE);
    }

    g_autoptr (GFile) file = g_file_resolve_relative_path (parent, "mount/file");
    g_autofree char *contents = NULL;

    g_assert_null (find_conflict_dialog ());
    g_assert_true (result.done_before_reply);
    g_assert_cmpuint (fixture->n_replies, ==, abort ? 0 : 1);
    g_assert_true (g_file_load_contents (file, NULL, &contents, NULL, NULL, NULL));
    g_assert_cmpstr (contents, ==, "mount/file");
}

int
main (int   argc,
      char *argv[])
{
    gtk_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    adw_init ();
    nautilus_register_resource ();
    nautilus_ensure_extension_points ();

    g_autoptr (NautilusFileUndoManager) undo_manager = nautilus_file_undo_manager_new ();
    g_autoptr (NautilusTagManager) tag_manager = nautilus_tag_manager_new_dummy ();

    #define ADD_TEST(path, data, func) \
            g_test_add (path, Fixture, data, fixture_set_up, func, fixture_tear_down)

    ADD_TEST ("/unmount-operation/dialog", NULL, test_dialog);
    ADD_TEST ("/unmount-operation/choice/unmount", GINT_TO_POINTER (0), test_choice);
    ADD_TEST ("/unmount-operation/choice/cancel", GINT_TO_POINTER (1), test_choice);
    ADD_TEST ("/unmount-operation/close", NULL, test_close);
    ADD_TEST ("/unmount-operation/close-window", NULL, test_close_window);
    ADD_TEST ("/unmount-operation/aborted", NULL, test_aborted);
    ADD_TEST ("/unmount-operation/operations/unmount", GINT_TO_POINTER (TRUE), test_cancel_operations);
    ADD_TEST ("/unmount-operation/operations/cancel", GINT_TO_POINTER (FALSE), test_cancel_operations);
    ADD_TEST ("/unmount-operation/operations/conflict", GINT_TO_POINTER (FALSE), test_cancel_conflict);
    ADD_TEST ("/unmount-operation/operations/aborted", GINT_TO_POINTER (TRUE), test_cancel_conflict);

    return g_test_run ();
}
