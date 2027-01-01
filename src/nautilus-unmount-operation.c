/*
 * Copyright © 2027 The Files contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define G_LOG_DOMAIN "nautilus-unmount-operation"

#include "nautilus-unmount-operation.h"

#include "nautilus-application.h"
#include "nautilus-file-operations.h"

#include <adwaita.h>
#include <gio/gdesktopappinfo.h>

/* A mount operation for unmounting, ejecting and stopping. If the volume is
 * busy, it shows which apps are using it and offers to unmount it anyway. That
 * also cancels our own file operations which are using it.
 *
 * GtkMountOperation leaves that dialog to GNOME Shell. Without it, GTK falls
 * back to a basic one, which can't tell the names of the apps on Wayland. */

#define DIALOG_KEY "nautilus-busy-dialog"
#define OPERATION_KEY "nautilus-mount-operation"
#define MOUNTS_KEY "nautilus-mount-roots"
#define REPLY_KEY "nautilus-pending-reply"
#define RESPONSE_CLOSE "close"
/* The first choice, e.g. "Unmount Anyway" or "Eject Anyway". */
#define CHOICE_FORCE 0
/* How long to let the cancelled file operations close their files. */
#define CANCEL_TIMEOUT_MS 3000
#define CANCEL_INTERVAL_MS 50
#define ICON_SIZE 32

/* Programs which run other programs, so they don't identify an app. */
static const char * const launchers[] =
{
    "bash", "dash", "electron", "env", "fish", "flatpak", "gjs", "gjs-console", "java",
    "node", "perl", "ruby", "sh", "zsh",
    NULL
};

static gboolean
is_launcher (const char *program)
{
    return g_strv_contains (launchers, program) || g_str_has_prefix (program, "python");
}

static char *
read_process_file (GPid        pid,
                   const char *name,
                   gsize      *length)
{
    g_autofree char *path = g_strdup_printf ("/proc/%d/%s", pid, name);
    char *contents = NULL;

    g_file_get_contents (path, &contents, length, NULL);

    return contents;
}

static GPid
get_parent_pid (GPid pid)
{
    g_autofree char *stat = read_process_file (pid, "stat", NULL);
    /* The program name is in parentheses and can contain any character. */
    const char *name_end = stat != NULL ? strrchr (stat, ')') : NULL;
    int parent_pid = 0;

    if (name_end != NULL)
    {
        sscanf (name_end, ") %*c %d", &parent_pid);
    }

    return parent_pid;
}

/** Get the file name of the program or, if it's an interpreter, of its script. */
static char *
get_program_name (GPid pid)
{
    g_autofree char *exe_path = g_strdup_printf ("/proc/%d/exe", pid);
    g_autofree char *exe = g_file_read_link (exe_path, NULL);
    gsize length = 0;
    g_autofree char *arguments = read_process_file (pid, "cmdline", &length);
    gsize first_length = arguments != NULL ? strlen (arguments) : 0;
    const char *program = exe != NULL ? exe : arguments;

    if (program == NULL || *program == '\0')
    {
        return NULL;
    }

    g_autofree char *name = g_path_get_basename (program);

    if (is_launcher (name) && first_length + 1 < length)
    {
        const char *script = arguments + first_length + 1;

        if (*script != '\0' && *script != '-')
        {
            return g_path_get_basename (script);
        }
    }

    return g_steal_pointer (&name);
}

static GAppInfo *
find_app_for_program (GList      *apps,
                      const char *program)
{
    if (program == NULL || is_launcher (program))
    {
        return NULL;
    }

    for (GList *l = apps; l != NULL; l = l->next)
    {
        const char *executable = g_app_info_get_executable (l->data);

        if (executable == NULL || g_desktop_app_info_get_nodisplay (l->data))
        {
            continue;
        }

        g_autofree char *name = g_path_get_basename (executable);

        if (g_str_equal (name, program))
        {
            return g_object_ref (l->data);
        }
    }

    return NULL;
}

/** Find the app by its systemd unit, e.g. app-gnome-org.gnome.Loupe-1234.scope
 * See https://systemd.io/DESKTOP_ENVIRONMENTS/ */
static GAppInfo *
find_app_for_unit (GPid pid)
{
    g_autofree char *cgroup = read_process_file (pid, "cgroup", NULL);

    if (cgroup == NULL)
    {
        return NULL;
    }

    g_autofree char *unit = g_path_get_basename (g_strstrip (cgroup));
    char *end = NULL;

    if (!g_str_has_prefix (unit, "app-"))
    {
        return NULL;
    }
    else if (g_str_has_suffix (unit, ".scope"))
    {
        end = strrchr (unit, '-');
    }
    else if (g_str_has_suffix (unit, ".service"))
    {
        end = strchr (unit, '@');
        end = end != NULL ? end : strrchr (unit, '.');
    }

    if (end == NULL)
    {
        return NULL;
    }

    *end = '\0';

    const char *escaped_id = strrchr (unit, '-');

    if (escaped_id == NULL)
    {
        return NULL;
    }

    /* Dashes in the ID are escaped as \x2d */
    g_auto (GStrv) id_parts = g_strsplit (escaped_id + 1, "\\x2d", -1);
    g_autofree char *id = g_strjoinv ("-", id_parts);
    g_autofree char *desktop_id = g_strconcat (id, ".desktop", NULL);

    return G_APP_INFO (g_desktop_app_info_new (desktop_id));
}

/** Find the app which the process belongs to, e.g. the terminal for a shell. */
static GAppInfo *
find_app_for_process (GList *apps,
                      GPid   pid)
{
    while (pid > 1)
    {
        g_autofree char *program = get_program_name (pid);
        GAppInfo *app = find_app_for_program (apps, program);

        if (app == NULL)
        {
            app = find_app_for_unit (pid);
        }

        if (app != NULL)
        {
            return app;
        }

        pid = get_parent_pid (pid);
    }

    return NULL;
}

static void
update_process_list (GtkListBox *list_box,
                     GArray     *processes)
{
    g_autolist (GAppInfo) apps = g_app_info_get_all ();
    g_autoptr (GHashTable) names = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

    gtk_list_box_remove_all (list_box);

    /* The PIDs are from outside of the sandbox, so they are of no use inside. */
    for (guint i = 0; i < processes->len && !nautilus_application_is_sandboxed (); i++)
    {
        GPid pid = g_array_index (processes, GPid, i);
        g_autoptr (GAppInfo) app = find_app_for_process (apps, pid);
        g_autofree char *name = app != NULL ? g_strdup (g_app_info_get_display_name (app))
                                            : get_program_name (pid);
        GIcon *app_icon = app != NULL ? g_app_info_get_icon (app) : NULL;
        g_autoptr (GIcon) icon = app_icon != NULL ? g_object_ref (app_icon)
                                                  : g_themed_icon_new ("application-x-executable");

        if (name == NULL || g_hash_table_contains (names, name))
        {
            continue;
        }

        GtkWidget *row = adw_action_row_new ();
        GtkWidget *image = gtk_image_new_from_gicon (icon);

        adw_preferences_row_set_use_markup (ADW_PREFERENCES_ROW (row), FALSE);
        adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), name);
        gtk_image_set_pixel_size (GTK_IMAGE (image), ICON_SIZE);
        adw_action_row_add_prefix (ADW_ACTION_ROW (row), image);
        gtk_list_box_append (list_box, row);

        g_hash_table_add (names, g_steal_pointer (&name));
    }

    gtk_widget_set_visible (GTK_WIDGET (list_box), g_hash_table_size (names) > 0);
}

/** Separate the dialog from its operation, so that only one of them ends the other.
 * This also resolves their reference cycle with the window. */
static GMountOperation *
steal_operation (AdwDialog *dialog)
{
    GMountOperation *operation = g_object_steal_data (G_OBJECT (dialog), OPERATION_KEY);

    if (operation != NULL)
    {
        g_object_set_data (G_OBJECT (operation), DIALOG_KEY, NULL);
    }

    return operation;
}

static gboolean
cancel_file_operations (GMountOperation *operation)
{
    GList *roots = g_object_get_data (G_OBJECT (operation), MOUNTS_KEY);

    return nautilus_file_operations_cancel_for_mounts (roots);
}

typedef struct
{
    GMountOperation *operation;
    gint64 end_time;
} PendingReply;

static void
pending_reply_free (PendingReply *pending)
{
    g_object_unref (pending->operation);
    g_free (pending);
}

static gboolean
reply_when_cancelled (gpointer user_data)
{
    PendingReply *pending = user_data;

    if (cancel_file_operations (pending->operation) &&
        g_get_monotonic_time () < pending->end_time)
    {
        return G_SOURCE_CONTINUE;
    }

    g_object_set_data (G_OBJECT (pending->operation), REPLY_KEY, NULL);
    g_mount_operation_reply (pending->operation, G_MOUNT_OPERATION_HANDLED);

    return G_SOURCE_REMOVE;
}

static void
on_response (AdwDialog  *dialog,
             const char *response)
{
    g_autoptr (GMountOperation) operation = steal_operation (dialog);

    if (operation == NULL)
    {
        return;
    }

    if (g_str_equal (response, RESPONSE_CLOSE))
    {
        g_mount_operation_reply (operation, G_MOUNT_OPERATION_ABORTED);
    }
    else
    {
        int choice = atoi (response);

        g_mount_operation_set_choice (operation, choice);

        if (choice == CHOICE_FORCE && cancel_file_operations (operation))
        {
            PendingReply *pending = g_new0 (PendingReply, 1);

            pending->operation = g_object_ref (operation);
            pending->end_time = g_get_monotonic_time () + CANCEL_TIMEOUT_MS * 1000;

            guint id = g_timeout_add_full (G_PRIORITY_DEFAULT, CANCEL_INTERVAL_MS,
                                           reply_when_cancelled, pending,
                                           (GDestroyNotify) pending_reply_free);

            g_object_set_data (G_OBJECT (operation), REPLY_KEY, GUINT_TO_POINTER (id));
        }
        else
        {
            g_mount_operation_reply (operation, G_MOUNT_OPERATION_HANDLED);
        }
    }
}

static void
on_parent_unmap (AdwDialog *dialog)
{
    /* The dialog goes away with its window, but without a response. */
    on_response (dialog, RESPONSE_CLOSE);
}

static AdwDialog *
create_dialog (GMountOperation *operation,
               const char      *message,
               const char     **choices)
{
    /* The first line is the heading. */
    g_auto (GStrv) lines = g_strsplit (message, "\n", 2);
    AdwDialog *dialog = adw_alert_dialog_new (lines[0], lines[0] != NULL ? lines[1] : NULL);
    GtkWidget *list_box = gtk_list_box_new ();

    gtk_list_box_set_selection_mode (GTK_LIST_BOX (list_box), GTK_SELECTION_NONE);
    gtk_widget_add_css_class (list_box, "boxed-list");
    adw_alert_dialog_set_extra_child (ADW_ALERT_DIALOG (dialog), list_box);

    /* The main choice comes first, but its button belongs at the end. */
    for (int i = g_strv_length ((GStrv) choices) - 1; i >= 0; i--)
    {
        g_autofree char *response = g_strdup_printf ("%d", i);

        adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog), response, choices[i]);
    }
    adw_alert_dialog_set_close_response (ADW_ALERT_DIALOG (dialog), RESPONSE_CLOSE);
    adw_alert_dialog_set_prefer_wide_layout (ADW_ALERT_DIALOG (dialog), TRUE);

    g_object_set_data_full (G_OBJECT (dialog), OPERATION_KEY,
                            g_object_ref (operation), g_object_unref);
    g_object_set_data (G_OBJECT (operation), DIALOG_KEY, dialog);
    g_signal_connect (dialog, "response", G_CALLBACK (on_response), NULL);

    return dialog;
}

static void
on_show_processes (GMountOperation  *operation,
                   const char       *message,
                   GArray           *processes,
                   const char      **choices)
{
    AdwDialog *dialog = g_object_get_data (G_OBJECT (operation), DIALOG_KEY);
    gboolean is_new = dialog == NULL;

    /* Don't let GTK show its own dialog. */
    g_signal_stop_emission_by_name (operation, "show-processes");

    if (g_object_get_data (G_OBJECT (operation), REPLY_KEY) != NULL)
    {
        /* The choice is already made. */
        return;
    }

    if (is_new)
    {
        dialog = create_dialog (operation, message, choices);
    }

    /* This is called again with the current processes as long as it's busy. */
    GtkWidget *list_box = adw_alert_dialog_get_extra_child (ADW_ALERT_DIALOG (dialog));
    update_process_list (GTK_LIST_BOX (list_box), processes);

    if (is_new)
    {
        GtkWindow *parent = gtk_mount_operation_get_parent (GTK_MOUNT_OPERATION (operation));

        if (parent != NULL)
        {
            g_signal_connect_object (parent, "unmap", G_CALLBACK (on_parent_unmap),
                                     dialog, G_CONNECT_SWAPPED);
        }

        adw_dialog_present (dialog, GTK_WIDGET (parent));
    }
}

static void
on_aborted (GMountOperation *operation)
{
    AdwDialog *dialog = g_object_get_data (G_OBJECT (operation), DIALOG_KEY);
    guint reply_id = GPOINTER_TO_UINT (g_object_steal_data (G_OBJECT (operation), REPLY_KEY));

    if (reply_id != 0)
    {
        g_source_remove (reply_id);
    }

    if (dialog != NULL)
    {
        g_autoptr (GMountOperation) stolen = steal_operation (dialog);

        adw_dialog_force_close (dialog);
    }
}

GMountOperation *
nautilus_unmount_operation_new (GtkWindow *parent)
{
    GMountOperation *operation = gtk_mount_operation_new (parent);

    g_signal_connect (operation, "show-processes", G_CALLBACK (on_show_processes), NULL);
    g_signal_connect (operation, "aborted", G_CALLBACK (on_aborted), NULL);

    return operation;
}

static void
free_roots (gpointer roots)
{
    g_list_free_full (roots, g_object_unref);
}

/** Add a mount which is going to be unmounted by the operation. */
void
nautilus_unmount_operation_add_mount (GMountOperation *operation,
                                      GMount          *mount)
{
    GList *roots = g_object_steal_data (G_OBJECT (operation), MOUNTS_KEY);

    roots = g_list_prepend (roots, g_mount_get_root (mount));
    g_object_set_data_full (G_OBJECT (operation), MOUNTS_KEY, roots, free_roots);
}

/** Add a drive whose mounts are all going to be unmounted by the operation. */
void
nautilus_unmount_operation_add_drive (GMountOperation *operation,
                                      GDrive          *drive)
{
    g_autolist (GVolume) volumes = g_drive_get_volumes (drive);

    for (GList *l = volumes; l != NULL; l = l->next)
    {
        g_autoptr (GMount) mount = g_volume_get_mount (l->data);

        if (mount != NULL)
        {
            nautilus_unmount_operation_add_mount (operation, mount);
        }
    }
}
