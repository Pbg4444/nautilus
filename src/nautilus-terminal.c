/*
 * nautilus-terminal: open directories in the terminal chosen in the preferences
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define G_LOG_DOMAIN "nautilus-terminal"

#include <config.h>

#include "nautilus-terminal.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>

#include "nautilus-dbus-launcher.h"
#include "nautilus-global-preferences.h"
#include "nautilus-ui-utilities.h"

/* The default terminal. It's launched over D-Bus, which supports remote locations. */
#define CONSOLE_DESKTOP_ID "org.gnome.Console.desktop"

/* Desktop entry key with the option to set the initial directory. From the
 * Default Terminal Execution Specification. If it ends with "=", then the
 * directory is part of the same argument. */
#define KEY_TERMINAL_ARG_DIR "X-TerminalArgDir"

/**
 * get_custom_terminal:
 *
 * Returns: (transfer full) (nullable): The terminal chosen by the user, or %NULL
 * if it is Console or it is not installed anymore.
 */
static GDesktopAppInfo *
get_custom_terminal (void)
{
    g_autofree char *id = g_settings_get_string (nautilus_preferences,
                                                 NAUTILUS_PREFERENCES_TERMINAL);

    if (id[0] == '\0' || g_str_equal (id, CONSOLE_DESKTOP_ID))
    {
        return NULL;
    }

    return g_desktop_app_info_new (id);
}

static gboolean
is_terminal (GAppInfo *app)
{
    if (!G_IS_DESKTOP_APP_INFO (app) || !g_app_info_should_show (app))
    {
        return FALSE;
    }

    const char *categories = g_desktop_app_info_get_categories (G_DESKTOP_APP_INFO (app));
    g_auto (GStrv) split = g_strsplit (categories != NULL ? categories : "", ";", -1);

    return g_strv_contains ((const char * const *) split, "TerminalEmulator");
}

static int
compare_names (gconstpointer a,
               gconstpointer b)
{
    return g_utf8_collate (g_app_info_get_name (G_APP_INFO (a)),
                           g_app_info_get_name (G_APP_INFO (b)));
}

/**
 * nautilus_terminal_get_installed:
 * @ids: (out): The desktop file IDs of the terminals
 * @names: (out): The display names of the terminals, in the same order
 *
 * Get the terminals that the user can choose from. The first one is always
 * Console, because it's the default.
 */
void
nautilus_terminal_get_installed (GStrv *ids,
                                 GStrv *names)
{
    g_autoptr (GStrvBuilder) ids_builder = g_strv_builder_new ();
    g_autoptr (GStrvBuilder) names_builder = g_strv_builder_new ();
    g_autolist (GAppInfo) apps = g_list_sort (g_app_info_get_all (), compare_names);

    g_strv_builder_add (ids_builder, CONSOLE_DESKTOP_ID);
    g_strv_builder_add (names_builder, _("Console"));

    for (GList *l = apps; l != NULL; l = l->next)
    {
        const char *id = g_app_info_get_id (l->data);

        if (is_terminal (l->data) && g_strcmp0 (id, CONSOLE_DESKTOP_ID) != 0)
        {
            g_strv_builder_add (ids_builder, id);
            g_strv_builder_add (names_builder, g_app_info_get_name (l->data));
        }
    }

    *ids = g_strv_builder_end (ids_builder);
    *names = g_strv_builder_end (names_builder);
}

/**
 * nautilus_terminal_get_menu_label:
 *
 * Returns: (transfer full): The label of the menu items which open a terminal
 */
char *
nautilus_terminal_get_menu_label (void)
{
    g_autoptr (GDesktopAppInfo) terminal = get_custom_terminal ();

    if (terminal == NULL)
    {
        return g_strdup (_("Open in Consol_e"));
    }

    /* Underscores would be taken as mnemonics */
    g_autoptr (GString) name = g_string_new (g_app_info_get_name (G_APP_INFO (terminal)));
    g_string_replace (name, "_", "__", 0);

    /* Translators: %s is the name of a terminal app. */
    return g_strdup_printf (_("Op_en in %s"), name->str);
}

/**
 * nautilus_terminal_can_open:
 * @directory: (nullable): The location of a directory
 *
 * Returns: Whether the chosen terminal can be opened in @directory
 */
gboolean
nautilus_terminal_can_open (GFile *directory)
{
    g_autoptr (GDesktopAppInfo) terminal = get_custom_terminal ();

    if (terminal == NULL)
    {
        return nautilus_dbus_launcher_is_available (nautilus_dbus_launcher_get (),
                                                    NAUTILUS_DBUS_LAUNCHER_CONSOLE);
    }

    return directory != NULL && g_file_peek_path (directory) != NULL;
}

/**
 * get_app_info_for_directory:
 *
 * There is no API to choose the directory in which an app is launched, but it
 * can be set in its desktop entry. So, make a modified copy of it.
 */
static GDesktopAppInfo *
get_app_info_for_directory (GDesktopAppInfo  *terminal,
                            const char       *path,
                            GError          **error)
{
    g_autoptr (GKeyFile) key_file = g_key_file_new ();

    if (!g_key_file_load_from_file (key_file,
                                    g_desktop_app_info_get_filename (terminal),
                                    G_KEY_FILE_KEEP_TRANSLATIONS,
                                    error))
    {
        return NULL;
    }

    /* Most terminals open in the directory they are launched from... */
    g_key_file_set_string (key_file, G_KEY_FILE_DESKTOP_GROUP,
                           G_KEY_FILE_DESKTOP_KEY_PATH, path);

    /* ...but those reusing a running instance may need to be told about it. */
    g_autofree char *option = g_desktop_app_info_get_string (terminal, KEY_TERMINAL_ARG_DIR);

    if (option != NULL && option[0] != '\0')
    {
        g_autofree char *quoted_path = g_shell_quote (path);
        g_autoptr (GString) exec = g_string_new (quoted_path);

        /* Don't take percent signs in the path as field codes */
        g_string_replace (exec, "%", "%%", 0);

        if (!g_str_has_suffix (option, "="))
        {
            g_string_prepend_c (exec, ' ');
        }
        g_string_prepend (exec, option);
        g_string_prepend_c (exec, ' ');
        g_string_prepend (exec, g_app_info_get_commandline (G_APP_INFO (terminal)));

        g_key_file_set_string (key_file, G_KEY_FILE_DESKTOP_GROUP,
                               G_KEY_FILE_DESKTOP_KEY_EXEC, exec->str);
    }

    /* D-Bus activation would ignore all of the above */
    g_key_file_set_boolean (key_file, G_KEY_FILE_DESKTOP_GROUP,
                            G_KEY_FILE_DESKTOP_KEY_DBUS_ACTIVATABLE, FALSE);

    GDesktopAppInfo *app_info = g_desktop_app_info_new_from_keyfile (key_file);

    if (app_info == NULL)
    {
        g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                             "Invalid desktop entry");
    }

    return app_info;
}

/**
 * nautilus_terminal_open:
 * @directory: The location of a directory
 * @window: The window from which the terminal is opened
 *
 * Open @directory in the chosen terminal.
 */
void
nautilus_terminal_open (GFile     *directory,
                        GtkWindow *window)
{
    g_autoptr (GDesktopAppInfo) terminal = get_custom_terminal ();

    if (terminal == NULL)
    {
        g_autofree char *uri = g_file_get_uri (directory);

        nautilus_dbus_launcher_call (nautilus_dbus_launcher_get (),
                                     NAUTILUS_DBUS_LAUNCHER_CONSOLE,
                                     "Open",
                                     g_variant_new_parsed ("([%s], @a{sv} {})", uri),
                                     window);
        return;
    }

    g_return_if_fail (g_file_peek_path (directory) != NULL);

    g_autoptr (GError) error = NULL;
    g_autoptr (GDesktopAppInfo) app_info = get_app_info_for_directory (terminal,
                                                                       g_file_peek_path (directory),
                                                                       &error);

    if (app_info != NULL)
    {
        GdkDisplay *display = window != NULL ?
                              gtk_widget_get_display (GTK_WIDGET (window)) :
                              gdk_display_get_default ();
        g_autoptr (GdkAppLaunchContext) context = gdk_display_get_app_launch_context (display);

        g_app_info_launch (G_APP_INFO (app_info), NULL, G_APP_LAUNCH_CONTEXT (context), &error);
    }

    if (error != NULL)
    {
        g_autofree char *message = g_strdup_printf (_("Details: %s"), error->message);

        g_warning ("Error launching terminal: %s", error->message);
        nautilus_show_ok_dialog (_("There was an error launching the app."),
                                 message,
                                 GTK_WIDGET (window));
    }
}
