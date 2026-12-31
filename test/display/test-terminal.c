/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define G_LOG_DOMAIN "test-terminal"

#include <test-utilities.h>

#include <nautilus-global-preferences.h>
#include <nautilus-terminal.h>

#include <glib/gstdio.h>

/* Writes its working directory and arguments, one per line */
#define TERMINAL_SCRIPT \
        "#!/bin/sh\n" \
        "{ pwd; printf '%s\\n' \"$@\"; } > \"$0.tmp\"\n" \
        "mv \"$0.tmp\" \"$0.out\"\n"

static void
create_terminal (const char *name,
                 const char *categories,
                 const char *extra_keys)
{
    g_autofree char *script = g_build_filename (g_get_user_data_dir (), name, NULL);
    g_autofree char *apps_dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);
    g_autofree char *id = g_strconcat (name, ".desktop", NULL);
    g_autofree char *desktop_path = g_build_filename (apps_dir, id, NULL);
    g_autofree char *desktop_entry = g_strdup_printf ("[Desktop Entry]\n"
                                                      "Type=Application\n"
                                                      "Name=%s\n"
                                                      "Exec=%s --new\n"
                                                      "Categories=%s\n"
                                                      "%s",
                                                      name, script, categories, extra_keys);

    g_mkdir_with_parents (apps_dir, 0700);
    g_assert_true (g_file_set_contents_full (script, TERMINAL_SCRIPT, -1,
                                             G_FILE_SET_CONTENTS_NONE, 0700, NULL));
    g_assert_true (g_file_set_contents (desktop_path, desktop_entry, -1, NULL));
}

static void
choose_terminal (const char *id)
{
    g_settings_set_string (nautilus_preferences, NAUTILUS_PREFERENCES_TERMINAL, id);
}

static void
assert_opens_directory (const char *terminal_name,
                        const char *option)
{
    g_autofree char *output_name = g_strconcat (terminal_name, ".out", NULL);
    g_autofree char *output_path = g_build_filename (g_get_user_data_dir (), output_name, NULL);
    /* Characters which are special in a shell and in desktop entries */
    g_autofree char *path = g_build_filename (test_get_tmp_dir (), "it's 100%U \"a\\b\" $HOME", NULL);
    g_autoptr (GFile) directory = g_file_new_for_path (path);
    g_autofree char *expected = NULL;
    g_autofree char *output = NULL;

    g_assert_cmpint (g_mkdir_with_parents (path, 0700), ==, 0);

    if (option == NULL)
    {
        expected = g_strdup_printf ("%s\n--new\n", path);
    }
    else
    {
        expected = g_strdup_printf ("%s\n--new\n%s%s\n", path, option, path);
    }

    g_assert_true (nautilus_terminal_can_open (directory));
    nautilus_terminal_open (directory, NULL);

    for (guint i = 0; i < 100 && !g_file_test (output_path, G_FILE_TEST_EXISTS); i++)
    {
        g_usleep (G_USEC_PER_SEC / 20);
    }

    g_assert_true (g_file_get_contents (output_path, &output, NULL, NULL));
    g_assert_cmpstr (output, ==, expected);

    test_clear_tmp_dir ();
}

static void
test_working_directory (void)
{
    choose_terminal ("plain.desktop");
    assert_opens_directory ("plain", NULL);
}

static void
test_directory_option (void)
{
    choose_terminal ("option.desktop");
    assert_opens_directory ("option", "--dir\n");
}

static void
test_directory_option_joined (void)
{
    choose_terminal ("joined.desktop");
    assert_opens_directory ("joined", "--dir=");
}

static void
test_menu_label (void)
{
    g_autofree char *default_label = nautilus_terminal_get_menu_label ();
    g_assert_cmpstr (default_label, ==, "Open in Consol_e");

    choose_terminal ("my_term.desktop");
    g_autofree char *custom_label = nautilus_terminal_get_menu_label ();
    g_assert_cmpstr (custom_label, ==, "Op_en in my__term");

    /* Only local paths can be passed to other terminals */
    g_autoptr (GFile) remote = g_file_new_for_uri ("starred:///");
    g_assert_false (nautilus_terminal_can_open (remote));

    choose_terminal ("missing.desktop");
    g_autofree char *fallback_label = nautilus_terminal_get_menu_label ();
    g_assert_cmpstr (fallback_label, ==, "Open in Consol_e");
}

static void
test_installed (void)
{
    g_auto (GStrv) ids = NULL;
    g_auto (GStrv) names = NULL;

    nautilus_terminal_get_installed (&ids, &names);

    g_assert_cmpuint (g_strv_length (ids), ==, g_strv_length (names));
    g_assert_cmpstr (ids[0], ==, "org.gnome.Console.desktop");
    g_assert_true (g_strv_contains ((const char * const *) ids, "plain.desktop"));
    g_assert_false (g_strv_contains ((const char * const *) ids, "hidden.desktop"));
    g_assert_false (g_strv_contains ((const char * const *) ids, "other.desktop"));
}

static void
run_and_reset (gconstpointer test_func)
{
    ((GTestFunc) test_func) ();
    g_settings_reset (nautilus_preferences, NAUTILUS_PREFERENCES_TERMINAL);
}

int
main (int   argc,
      char *argv[])
{
    test_isolate_user_dirs ();
    gtk_test_init (&argc, &argv, NULL);
    nautilus_global_preferences_init ();

    /* Do this before anything looks for apps, because the result is cached */
    create_terminal ("plain", "System;TerminalEmulator;", "");
    create_terminal ("option", "TerminalEmulator;",
                     "DBusActivatable=true\nX-TerminalArgDir=--dir\n");
    create_terminal ("joined", "TerminalEmulator;", "X-TerminalArgDir=--dir=\n");
    create_terminal ("my_term", "TerminalEmulator;", "");
    create_terminal ("hidden", "TerminalEmulator;", "NoDisplay=true\n");
    create_terminal ("other", "System;", "");

    g_test_add_data_func ("/terminal/open/working-directory", test_working_directory, run_and_reset);
    g_test_add_data_func ("/terminal/open/option", test_directory_option, run_and_reset);
    g_test_add_data_func ("/terminal/open/option-joined", test_directory_option_joined, run_and_reset);
    g_test_add_data_func ("/terminal/menu-label", test_menu_label, run_and_reset);
    g_test_add_data_func ("/terminal/installed", test_installed, run_and_reset);

    return g_test_run ();
}
