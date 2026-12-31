// 手机, the page of 信箱: which phone, what may be sent and why not, and the text of the Buffer.
// Sending itself goes to rimes-account and is tried with real windows in account/tests/devices_desktop_test.py.
#include "phone_workspace.hpp"
#include <iostream>
#include <stdexcept>
using namespace rimes::mailbox;
using Phone = rimes::account::PhoneSending::Phone;
namespace {
void Check(bool value, const char* detail) { if (!value) throw std::runtime_error(detail); }
void Settle(int rounds = 10) {
    for (int i = 0; i < rounds; ++i) {
        while (gtk_events_pending()) gtk_main_iteration();
        g_usleep(5000);
    }
}
struct Search { const std::string* name; GtkWidget* found; };
GtkWidget* Find(GtkWidget* root, const std::string& name) {
    if (name == gtk_widget_get_name(root)) return root;
    Search search{&name, nullptr};
    if (GTK_IS_CONTAINER(root))
        gtk_container_forall(GTK_CONTAINER(root), +[](GtkWidget* child, gpointer data) {
            auto* state = static_cast<Search*>(data);
            if (!state->found) state->found = Find(child, *state->name);
        }, &search);
    return search.found;
}
bool Chosen(GtkWidget* widget) { return gtk_style_context_has_class(gtk_widget_get_style_context(widget), "selected"); }
std::string Written(GtkWidget* view) {
    auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter begin{}, end{};
    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    auto* raw = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
    std::string text = raw;
    g_free(raw);
    return text;
}
void Write(GtkWidget* view, const char* text) { gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text, -1); }
}
int main(int argc, char** argv) {
    try {
        Check(gtk_init_check(&argc, &argv), "display unavailable");
        bool locked = false;
        std::string in_buffer = "缓冲区里的一句", refusal;
        int asked = 0;
        PhoneWorkspace::Options options;
        options.buffer_text = [&]() -> std::string {
            ++asked;
            if (!refusal.empty()) throw std::runtime_error(refusal);
            return in_buffer;
        };
        options.allowed = [&] { return !locked; };
        auto* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_default_size(GTK_WINDOW(window), 640, 420);
        PhoneWorkspace page(nullptr, options);
        gtk_container_add(GTK_CONTAINER(window), page.Widget());
        gtk_widget_show(window);
        gtk_widget_show(page.Widget());
        Settle();
        auto* root = page.Widget();
        auto* input = Find(root, "mailbox-phone-input");
        auto* take = Find(root, "mailbox-phone-take");
        auto* send = Find(root, "mailbox-phone-send");
        auto* state = Find(root, "mailbox-phone-state");
        auto* list = Find(root, "mailbox-phone-list");
        Check(input && take && send && state && list, "a part of the page is missing");
        auto said = [&] { return std::string(gtk_label_get_text(GTK_LABEL(state))); };
        auto usable = [](GtkWidget* widget) { return gtk_widget_get_sensitive(widget) != FALSE; };

        // No phone: one line says why, and nothing can be written or sent.
        Check(said().find("还没有配对的手机") == 0 && !usable(input) && !usable(take) && !usable(send) && !gtk_widget_get_visible(list),
              "without a phone something is offered");

        // Phones of the account, but no membership: the service's own words.
        page.Show({{"a", "口袋里的手机"}, {"b", "旧手机"}}, false, "发送到手机是会员功能");
        Settle();
        Check(said() == "发送到手机是会员功能" && !usable(send) && !usable(take), "sending is offered to one who may not");

        // A member: the first phone is the chosen one; an empty or blank text is not sent.
        page.Show({{"a", "口袋里的手机"}, {"b", "旧手机"}}, true, "");
        Settle();
        auto* first = Find(root, "mailbox-phone-a");
        auto* second = Find(root, "mailbox-phone-b");
        Check(first && second && Chosen(first) && !Chosen(second), "the first phone is not the chosen one");
        Check(said().empty() && usable(input) && usable(take) && !usable(send), "an empty text can be sent");
        Write(input, "  \n ");
        Check(!usable(send), "a blank text can be sent");
        Write(input, "一句话");
        Check(usable(send), "a text cannot be sent");
        gtk_button_clicked(GTK_BUTTON(second));
        Settle();
        Check(Chosen(second) && !Chosen(first) && Find(root, "mailbox-phone-b") == second, "the choice did not move, or the buttons were made anew");
        Check(std::string(atk_object_get_name(gtk_widget_get_accessible(second))) == "已选：旧手机", "the choice is not spoken");

        // The text of the Buffer comes to where the cursor is; what was written stays.
        gtk_button_clicked(GTK_BUTTON(take));
        Settle(40);
        Check(asked == 1 && Written(input) == "一句话缓冲区里的一句" && said() == "已取用缓冲区文字", "the text of the Buffer did not come");
        in_buffer = " \n";
        gtk_button_clicked(GTK_BUTTON(take));
        Settle(40);
        Check(Written(input) == "一句话缓冲区里的一句" && said() == "缓冲区里没有文字", "an empty Buffer changed the text");
        refusal = "当前是受保护的输入，无法取用";
        gtk_button_clicked(GTK_BUTTON(take));
        Settle(40);
        Check(Written(input) == "一句话缓冲区里的一句" && said() == refusal && usable(take), "a refusal is not said, or the button stayed gray");
        // Writing on clears what was said before.
        Write(input, "另一句");
        Check(said().empty(), "an old line stayed");

        // A locked session: nothing goes, and the reason stands there until it is opened.
        locked = true;
        page.Refresh();
        Check(said() == "会话已锁定，解锁后可发送" && !usable(send) && !usable(take), "a locked session can send");
        const int before = asked;
        gtk_button_clicked(GTK_BUTTON(take));
        gtk_button_clicked(GTK_BUTTON(send));
        Settle(20);
        Check(asked == before && Written(input) == "另一句", "a locked session asked the Buffer");
        locked = false;
        page.Refresh();
        Check(said().empty() && usable(send), "the page did not come back");

        // The chosen phone is unpaired: the one that is left is chosen. None is left: the first line again.
        page.Show({{"a", "口袋里的手机"}}, true, "");
        Settle();
        Check(Find(root, "mailbox-phone-a") && Chosen(Find(root, "mailbox-phone-a")) && !Find(root, "mailbox-phone-b"), "a phone that is gone is still chosen");
        page.Show({}, true, "");
        Settle();
        Check(said().find("还没有配对的手机") == 0 && !usable(send) && Written(input) == "另一句", "the last phone went, and something is still offered");

        // The window may go while the Buffer is still being asked.
        page.Show({{"a", "口袋里的手机"}}, true, "");
        gtk_button_clicked(GTK_BUTTON(take));
        gtk_widget_destroy(window);
        Settle(40);
        std::cout << "Mailbox 手机: no phone, no membership, the chosen phone, blank texts, the text of the Buffer, a locked session and unpairing passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: mailbox phone page: " << error.what() << "\n";
        return 1;
    }
}
