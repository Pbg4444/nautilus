/*
 * Copyright © 2027 The Files contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "test-unmount-operation"

#include <nautilus-unmount-operation.h>

#include <adwaita.h>

static const char *choices[] = { "Unmount Anyway", "Cancel", NULL };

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
test_choice (Fixture       *fixture,
             gconstpointer  user_data)
{
    AdwAlertDialog *dialog = show_processes (fixture);
    int choice = GPOINTER_TO_INT (user_data);
    g_autofree char *response = g_strdup_printf ("%d", choice);

    g_signal_emit_by_name (dialog, "response", response);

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

int
main (int   argc,
      char *argv[])
{
    gtk_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    adw_init ();

    #define ADD_TEST(path, data, func) \
            g_test_add (path, Fixture, data, fixture_set_up, func, fixture_tear_down)

    ADD_TEST ("/unmount-operation/dialog", NULL, test_dialog);
    ADD_TEST ("/unmount-operation/choice/unmount", GINT_TO_POINTER (0), test_choice);
    ADD_TEST ("/unmount-operation/choice/cancel", GINT_TO_POINTER (1), test_choice);
    ADD_TEST ("/unmount-operation/close", NULL, test_close);
    ADD_TEST ("/unmount-operation/close-window", NULL, test_close_window);
    ADD_TEST ("/unmount-operation/aborted", NULL, test_aborted);

    return g_test_run ();
}
