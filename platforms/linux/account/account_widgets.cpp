#include "account_widgets.hpp"

namespace rimes::account {
using namespace desktop;
namespace {
void Margins(GtkWidget* widget, int sides, int ends) {
    gtk_widget_set_margin_start(widget, sides);
    gtk_widget_set_margin_end(widget, sides);
    gtk_widget_set_margin_top(widget, ends);
    gtk_widget_set_margin_bottom(widget, ends);
}
} // namespace

void Later(std::function<void()> work) {
    g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer data) -> gboolean {
        (*static_cast<std::function<void()>*>(data))();
        return G_SOURCE_REMOVE;
    }, new std::function<void()>(std::move(work)), +[](gpointer data) { delete static_cast<std::function<void()>*>(data); });
}
GtkWidget* Text(const std::string& text, const char* style) {
    auto* label = Label(text, style);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    gtk_widget_set_hexpand(label, TRUE);
    return label;
}
std::string String(const Json& object, const char* name) {
    const auto found = object.find(name);
    return found != object.end() && found->is_string() ? found->get<std::string>() : "";
}
GtkWidget* Entry(const std::string& title, const std::string& value, const std::string& detail, std::initializer_list<GtkWidget*> controls) {
    auto* card = Class(Column(0), "shortcut-row");
    gtk_widget_set_size_request(card, 650, -1);
    auto* row = Row(8);
    Margins(row, 12, 9);
    auto* words = Column(3);
    gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
    Add(words, Label(title, "name"));
    if (!value.empty()) Add(words, Text(value, "gateway-detail"));
    if (!detail.empty()) Add(words, Text(detail, "caption"));
    Add(row, words, true);
    for (auto* control : controls) {
        if (!control) continue;
        gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
        Add(row, control);
    }
    Add(card, row);
    return card;
}
GtkWidget* Card(const std::string& title, const std::string& text, bool is_problem, std::initializer_list<GtkWidget*> buttons) {
    auto* card = Class(Column(10), "panel");
    gtk_widget_set_size_request(card, 650, -1);
    if (!title.empty()) Add(card, Label(title, "name"));
    if (!text.empty()) Add(card, Text(text, is_problem ? "error" : "gateway-detail"));
    if (buttons.size()) {
        auto* row = Row(8);
        for (auto* button : buttons) Add(row, button);
        Add(card, row);
    }
    return card;
}
GtkWidget* Heading(const std::string& title) {
    auto* label = Label(title, "section");
    gtk_widget_set_margin_top(label, 6);
    return label;
}
GtkWidget* Question(GtkWindow* parent, const std::string& title, const std::string& text) {
    auto* dialog = gtk_message_dialog_new(parent, GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT), GTK_MESSAGE_OTHER, GTK_BUTTONS_NONE, "%s", title.c_str());
    gtk_window_set_title(GTK_WINDOW(dialog), "XSIME 设置");
    if (!text.empty()) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", text.c_str());
    return dialog;
}
void Answer(GtkWidget* dialog, std::function<void(int)> answered) {
    g_signal_connect_data(dialog, "response", G_CALLBACK((+[](GtkDialog*, int response, gpointer data) {
        const auto work = *static_cast<std::function<void(int)>*>(data); // it may close the dialog
        work(response);
    })), new std::function<void(int)>(std::move(answered)), +[](gpointer data, GClosure*) { delete static_cast<std::function<void(int)>*>(data); }, GConnectFlags(0));
    gtk_widget_show(dialog); // not all of it: a place for a picture stays empty
}
void Tell(GtkWindow* parent, const std::string& title, const std::string& text) {
    auto* dialog = Question(parent, title, text);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "好", GTK_RESPONSE_CLOSE);
    Answer(dialog, [dialog](int) { gtk_widget_destroy(dialog); });
}
void Confirm(GtkWindow* parent, const std::string& title, const std::string& text, const char* action, std::function<void()> agreed) {
    auto* dialog = Question(parent, title, text);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, action, GTK_RESPONSE_ACCEPT, nullptr);
    Answer(dialog, [dialog, agreed = std::move(agreed)](int response) {
        gtk_widget_destroy(dialog);
        if (response == GTK_RESPONSE_ACCEPT) agreed();
    });
}
} // namespace rimes::account
