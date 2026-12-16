/* Optional GTK 3 module for the standalone G4 editor copy only. No event changes. */
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

static int output = -1;

static gboolean observe_scroll(GSignalInvocationHint *hint, guint n, const GValue *args, gpointer data)
{
    (void)hint;
    (void)data;
    if (n != 2)
        return TRUE;
    GtkWidget *widget = g_value_get_object(args);
    const GdkEvent *event = g_value_get_boxed(args + 1);
    if (!event || event->type != GDK_SCROLL ||
        !(GTK_IS_TEXT_VIEW(widget) || GTK_IS_SCROLLED_WINDOW(widget)))
        return TRUE;
    GtkWidget *top = gtk_widget_get_toplevel(widget);
    GdkWindow *window = gtk_widget_get_window(top);
    if (!GDK_IS_X11_WINDOW(window) || !GTK_IS_WINDOW(top) || !gtk_window_is_active(GTK_WINDOW(top)))
        return TRUE;
    GdkDevice *device = gdk_event_get_source_device(event);
    double dx = 0, dy = 0;
    gboolean smooth = gdk_event_get_scroll_deltas(event, &dx, &dy);
    char x[G_ASCII_DTOSTR_BUF_SIZE], y[G_ASCII_DTOSTR_BUF_SIZE];
    dprintf(output, "scroll,%d,%lu,%u,%d,%s,%d,%d,%s,%s,%d\n", (int)getpid(),
            gdk_x11_window_get_xid(window), gdk_event_get_time(event),
            device ? gdk_x11_device_get_id(device) : -1,
            GTK_IS_TEXT_VIEW(widget) ? "text" : "scroller", event->scroll.direction, smooth,
            g_ascii_dtostr(x, sizeof x, dx), g_ascii_dtostr(y, sizeof y, dy),
            gdk_event_is_scroll_stop_event(event));
    return TRUE; /* Retain this emission hook. The event handler result is untouched. */
}

G_MODULE_EXPORT void gtk_module_init(gint *argc, gchar ***argv)
{
    (void)argc;
    (void)argv;
    if (output >= 0 || g_strcmp0(g_getenv("FARLOOM_WHEEL_OBSERVE"), "1") != 0 ||
        g_strcmp0(g_get_prgname(), "gedit") != 0)
        return;
    /* The G4 trial runs one editor per private working directory. */
    output = open("wheel-gtk.csv", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (output < 0)
        return;
    gpointer klass = g_type_class_ref(GTK_TYPE_WIDGET);
    guint signal = g_signal_lookup("scroll-event", GTK_TYPE_WIDGET);
    gulong hook = signal ? g_signal_add_emission_hook(signal, 0, observe_scroll, NULL, NULL) : 0;
    g_type_class_unref(klass);
    dprintf(output, "init,%d,%u.%u.%u,%lu\n", (int)getpid(), gtk_get_major_version(),
            gtk_get_minor_version(), gtk_get_micro_version(), hook);
}
