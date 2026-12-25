// GTK module for the tests only: tells what the windows of an unchanged
// XSIME program show and where, so that a test can press the real buttons with
// the real mouse. Loaded with GTK_MODULES; does nothing without XSIME_WINDOW_PROBE.
#include <gio/gio.h>
#include <gio/gunixsocketaddress.h>
#include <gtk/gtk.h>
#include <nlohmann/json.hpp>
#include <string>
#include <unistd.h>

namespace {
using Json = nlohmann::json;

std::string String(const char* value) { return value ? value : ""; }

std::string Text(GtkWidget* widget) {
    if (GTK_IS_LABEL(widget)) return String(gtk_label_get_text(GTK_LABEL(widget)));
    if (GTK_IS_ENTRY(widget)) return String(gtk_entry_get_text(GTK_ENTRY(widget)));
    if (GTK_IS_TEXT_VIEW(widget)) {
        GtkTextIter start{}, end{};
        auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(widget));
        gtk_text_buffer_get_bounds(buffer, &start, &end);
        auto* raw = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        const std::string text = raw;
        g_free(raw);
        return text;
    }
    if (GTK_IS_COMBO_BOX_TEXT(widget)) {
        auto* raw = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(widget));
        const auto text = String(raw);
        g_free(raw);
        return text;
    }
    return "";
}

struct Walk {
    Json* rows;
    GtkWidget* top;
    int parent, left, top_edge;
    GdkRectangle clip;
};

void Visit(GtkWidget* widget, gpointer data) {
    const auto& walk = *static_cast<Walk*>(data);
    if (!gtk_widget_get_mapped(widget)) return;
    GtkAllocation size{};
    gtk_widget_get_allocation(widget, &size);
    int x = 0, y = 0;
    gtk_widget_translate_coordinates(widget, walk.top, 0, 0, &x, &y);
    GdkRectangle bounds{x, y, size.width, size.height}, shown{};
    const bool visible = gdk_rectangle_intersect(&bounds, &walk.clip, &shown);
    Json row{{"type", G_OBJECT_TYPE_NAME(widget)},
             {"name", String(gtk_widget_get_name(widget))},
             {"label", String(atk_object_get_name(gtk_widget_get_accessible(widget)))},
             {"text", Text(widget)},
             {"button", static_cast<bool>(GTK_IS_BUTTON(widget) || GTK_IS_SWITCH(widget))},
             {"enabled", static_cast<bool>(gtk_widget_is_sensitive(widget))},
             {"focus", static_cast<bool>(gtk_widget_has_focus(widget))},
             {"parent", walk.parent},
             {"box", {walk.left + x, walk.top_edge + y, size.width, size.height}}};
    if (visible)
        row["at"] = {walk.left + shown.x + shown.width / 2, walk.top_edge + shown.y + shown.height / 2};
    Json classes = Json::array();
    auto* names = gtk_style_context_list_classes(gtk_widget_get_style_context(widget));
    for (auto* item = names; item; item = item->next) classes.push_back(static_cast<const char*>(item->data));
    g_list_free(names);
    row["classes"] = std::move(classes);
    const int self = static_cast<int>(walk.rows->size());
    walk.rows->push_back(std::move(row));
    if (!GTK_IS_CONTAINER(widget)) return;
    Walk next{walk.rows, walk.top, self, walk.left, walk.top_edge, walk.clip};
    if (GTK_IS_SCROLLED_WINDOW(widget) || GTK_IS_VIEWPORT(widget)) next.clip = shown;
    gtk_container_forall(GTK_CONTAINER(widget), Visit, &next);
}

Json Tree() {
    Json rows = Json::array();
    auto* windows = gtk_window_list_toplevels();
    for (auto* item = windows; item; item = item->next) {
        auto* top = GTK_WIDGET(item->data);
        if (!gtk_widget_get_mapped(top)) continue;
        int left = 0, top_edge = 0;
        gdk_window_get_origin(gtk_widget_get_window(top), &left, &top_edge);
        GtkAllocation size{};
        gtk_widget_get_allocation(top, &size);
        Walk walk{&rows, top, -1, left, top_edge, {0, 0, size.x + size.width, size.y + size.height}};
        const auto at = rows.size();
        Visit(top, &walk);
        if (rows.size() == at) continue;
        rows[at]["title"] = String(gtk_window_get_title(GTK_WINDOW(top)));
        rows[at]["active"] = static_cast<bool>(gtk_window_is_active(GTK_WINDOW(top)));
    }
    g_list_free(windows);
    return rows;
}

gboolean Answer(GSocketService*, GSocketConnection* connection, GObject*, gpointer) {
    const auto body = Tree().dump(-1, ' ', false, Json::error_handler_t::replace);
    g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(connection)), body.data(), body.size(),
                              nullptr, nullptr, nullptr);
    g_io_stream_close(G_IO_STREAM(connection), nullptr, nullptr);
    return TRUE;
}
}  // namespace

extern "C" G_MODULE_EXPORT void gtk_module_init(gint*, gchar***) {
    const auto* folder = g_getenv("XSIME_WINDOW_PROBE");
    if (!folder || !*folder) return;
    const auto path = std::string(folder) + "/" + String(g_get_prgname()) + "-" + std::to_string(getpid()) + ".sock";
    auto* service = g_socket_service_new();
    auto* address = g_unix_socket_address_new(path.c_str());
    GError* error = nullptr;
    if (!g_socket_listener_add_address(G_SOCKET_LISTENER(service), address, G_SOCKET_TYPE_STREAM,
                                       G_SOCKET_PROTOCOL_DEFAULT, nullptr, nullptr, &error)) {
        g_printerr("window probe: %s\n", error->message);
        g_clear_error(&error);
        g_object_unref(address);
        g_object_unref(service);
        return;
    }
    g_object_unref(address);
    g_signal_connect(service, "incoming", G_CALLBACK(Answer), nullptr);
    g_socket_service_start(service);
}
