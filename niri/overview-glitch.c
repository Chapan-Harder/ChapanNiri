#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gtk/gtk.h>

#include <math.h>
#include <stdint.h>

#define OVERLAY_DURATION_MS 300
#define OVERVIEW_TOGGLE_DELAY_MS 100
#define APP_ID "com.chapaniri.overview-glitch"

// When TRUE, only draw the glitch overlay. Used by the hot-corner watcher,
// where niri has already toggled the overview itself.
static gboolean g_overlay_only = FALSE;

typedef struct {
    GtkWidget *window;
    GtkWidget *area;
    gint64 started_ms;
    gint64 elapsed_ms;
} OverlayState;

static void
write_marker(void)
{
    // The hot-corner watcher skips overview events caused by this helper if
    // the marker is fresh, preventing a duplicated overlay.
    char *path = g_build_filename(
        g_get_user_runtime_dir(), "niri-overview-glitch.marker", NULL);
    g_file_set_contents(path, "", 0, NULL);
    g_free(path);
}

static double
noise(int row, int frame)
{
    uint32_t value = (uint32_t)(row + 1) * 374761393u
                   + (uint32_t)(frame + 1) * 668265263u;
    value = (value ^ (value >> 13)) * 1274126177u;
    value ^= value >> 16;
    return (double)(value & 0xffffffu) / 16777215.0;
}

static void
toggle_overview(void)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) process = g_subprocess_new(
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
        &error,
        "niri", "msg", "action", "toggle-overview", NULL);

    if (process == NULL) {
        g_warning("Could not toggle the Niri overview: %s", error->message);
    }
}

static gboolean
toggle_overview_once(gpointer user_data)
{
    (void)user_data;
    toggle_overview();
    return G_SOURCE_REMOVE;
}

static void
make_click_through(GtkWidget *widget, gpointer user_data)
{
    (void)user_data;

    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    if (surface == NULL)
        return;

    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surface, empty);
    cairo_region_destroy(empty);
}

static void
draw_glitch(GtkDrawingArea *area,
            cairo_t *cr,
            int width,
            int height,
            gpointer user_data)
{
    (void)area;

    OverlayState *state = user_data;
    double progress = (double)state->elapsed_ms / OVERLAY_DURATION_MS;
    progress = CLAMP(progress, 0.0, 1.0);

    double intensity = sin(progress * G_PI);
    int frame = (int)(progress * 28.0);

    if (width <= 0 || height <= 0 || intensity <= 0.001)
        return;

    // Strong scanlines keep the overlay visually connected to the window shader.
    cairo_set_source_rgba(cr, 0.0, 1.0, 0.18, 0.055 * intensity);
    for (int y = frame % 5; y < height; y += 5) {
        cairo_rectangle(cr, 0, y, width, 2);
        cairo_fill(cr);
    }

    int row_height = 14;
    int rows = height / row_height + 1;

    for (int row = 0; row < rows; row++) {
        double band = noise(row, frame);
        double gate = noise(row * 7 + 3, frame * 19 + 5);
        if (gate < 0.46)
            continue;

        double shift = (band - 0.5) * width * 0.095 * intensity;
        double y = row * row_height;
        double band_height = 5.0 + band * 11.0;
        double alpha = 1.0;

        // Main green tear.
        cairo_set_source_rgba(cr, 0.0, 1.0, 0.18, alpha);
        cairo_rectangle(cr, shift, y, width, band_height);
        cairo_fill(cr);

        // Cyan and magenta channel ghosts, matching the RGB split.
        cairo_set_source_rgba(cr, 0.0, 0.8, 1.0, alpha * 0.95);
        cairo_rectangle(cr, shift + 5.0, y, width, 3.0);
        cairo_fill(cr);

        cairo_set_source_rgba(cr, 1.0, 0.0, 0.65, alpha * 0.90);
        cairo_rectangle(cr, shift - 5.0, y + band_height - 3.0, width, 3.0);
        cairo_fill(cr);

        // Occasional dark dropout block.
        if (noise(row * 11 + 13, frame * 29 + 7) > 0.84) {
            double block_width = width * (0.12 + noise(row, frame + 11) * 0.26);
            double block_x = width * noise(row + 17, frame * 3);
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.38 * intensity);
            cairo_rectangle(cr, block_x + shift, y, block_width, row_height);
            cairo_fill(cr);
        }
    }

    // Sparse vertical transmission-noise bars.
    for (int column = 0; column < 12; column++) {
        double gate = noise(column * 31 + 5, frame * 13 + 2);
        if (gate < 0.84)
            continue;

        double x = noise(column + 23, frame * 17 + 3) * width;
        double bar_height = height * (0.12 + noise(column, frame + 31) * 0.30);
        double y = noise(column * 5 + 19, frame + 37) * (height - bar_height);
        cairo_set_source_rgba(cr, 0.0, 1.0, 0.30, 0.20 * intensity);
        cairo_rectangle(cr, x, y, 4.0, bar_height);
        cairo_fill(cr);
    }
}

static gboolean
tick(GtkWidget *widget, GdkFrameClock *frame_clock, gpointer user_data)
{
    (void)frame_clock;

    OverlayState *state = user_data;
    state->elapsed_ms = g_get_monotonic_time() / 1000 - state->started_ms;
    gtk_widget_queue_draw(widget);

    if (state->elapsed_ms >= OVERLAY_DURATION_MS) {
        gtk_window_destroy(GTK_WINDOW(state->window));
        return G_SOURCE_REMOVE;
    }

    return G_SOURCE_CONTINUE;
}

static void
free_state(GtkWidget *widget, gpointer user_data)
{
    (void)widget;
    g_free(user_data);
}

static void
activate(GtkApplication *application, gpointer user_data)
{
    (void)user_data;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(
        css,
        ".overview-glitch-overlay { background: transparent; box-shadow: none; }");
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    OverlayState *state = g_new0(OverlayState, 1);
    state->started_ms = g_get_monotonic_time() / 1000;
    state->window = gtk_application_window_new(application);
    state->area = gtk_drawing_area_new();

    GtkWindow *window = GTK_WINDOW(state->window);
    GdkDisplay *display = gdk_display_get_default();
    GListModel *monitors = gdk_display_get_monitors(display);
    if (g_list_model_get_n_items(monitors) > 0) {
        GdkMonitor *monitor = GDK_MONITOR(g_list_model_get_item(monitors, 0));
        GdkRectangle geometry;
        gdk_monitor_get_geometry(monitor, &geometry);
        gtk_window_set_default_size(window, geometry.width, geometry.height);
        g_object_unref(monitor);
    }
    gtk_widget_add_css_class(state->window, "overview-glitch-overlay");
    gtk_window_set_decorated(window, FALSE);
    gtk_window_set_resizable(window, FALSE);
    gtk_widget_set_can_focus(state->window, FALSE);
    gtk_window_set_child(window, state->area);

    gtk_layer_init_for_window(window);
    gtk_layer_set_layer(window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(window, "niri-overview-glitch");
    gtk_layer_set_keyboard_mode(window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(window, -1);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);

    gtk_drawing_area_set_draw_func(
        GTK_DRAWING_AREA(state->area), draw_glitch, state, NULL);
    gtk_widget_add_tick_callback(state->area, tick, state, NULL);
    g_signal_connect(state->window, "realize", G_CALLBACK(make_click_through), NULL);
    g_signal_connect(state->window, "destroy", G_CALLBACK(free_state), state);

    gtk_window_present(window);

    if (!g_overlay_only) {
        write_marker();
        g_timeout_add(OVERVIEW_TOGGLE_DELAY_MS, toggle_overview_once, NULL);
    }
}

int
main(int argc, char **argv)
{
    // This overlay is small and short-lived; Cairo avoids Vulkan swapchain
    // warnings when the layer surface disappears after only 300 ms.
    g_setenv("GSK_RENDERER", "cairo", TRUE);

    for (int i = 1; i < argc; i++) {
        if (g_strcmp0(argv[i], "--overlay-only") == 0) {
            g_overlay_only = TRUE;
            argc = 1;
            break;
        }
    }

    GtkApplication *application = gtk_application_new(
        APP_ID, G_APPLICATION_NON_UNIQUE);
    g_signal_connect(application, "activate", G_CALLBACK(activate), NULL);

    int status = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    return status;
}
