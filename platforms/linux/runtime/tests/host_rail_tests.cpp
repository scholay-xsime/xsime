// What 缓冲区, 胶囊, 信箱 and 设置 share: the row of the four places and the column of pages.
#include "host_rail.hpp"
#include <iostream>
#include <stdexcept>
using namespace rimes::desktop;
namespace {
void Check(bool value, const char* detail) { if (!value) throw std::runtime_error(detail); }
void Settle() {
    for (int i = 0; i < 10; ++i) {
        while (gtk_events_pending()) gtk_main_iteration();
        g_usleep(5000);
    }
}
struct Search {
    const std::string* name;
    GtkWidget* found;
};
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
bool Selected(GtkWidget* widget) { return gtk_style_context_has_class(gtk_widget_get_style_context(widget), "selected"); }
std::string Spoken(GtkWidget* widget) { return atk_object_get_name(gtk_widget_get_accessible(widget)); }
}
int main(int argc, char** argv) {
    try {
        Check(gtk_init_check(&argc, &argv), "display unavailable");
        Check(HostTitle(Host::Buffer) == "缓冲区" && HostTitle(Host::Capsule) == "胶囊" && HostTitle(Host::Mailbox) == "信箱" &&
              HostTitle(Host::Settings) == "设置", "the names of the places");
        std::string page, failure;
        int foot = 0;
        std::vector<Host> opened;
        auto* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_default_size(GTK_WINDOW(window), 400, 300);
        auto* whole = Column(0);
        gtk_container_add(GTK_CONTAINER(window), whole);
        HostBar bar(Host::Mailbox, [&](const std::string& text) { failure = text; }, [&](Host host) { opened.push_back(host); });
        Add(whole, bar.Widget());
        auto* row = Row(0);
        Add(whole, row, true);
        HostRail rail([&](const std::string& id) { page = id; });
        Add(row, rail.Widget());
        Add(row, gtk_label_new("content"), true);
        rail.SetPages({{"inbox", "收件", "tray"}, {"chat", "对话", "bubble.left", "named-by-the-window"}});
        rail.Select("inbox");
        gtk_widget_show_all(window);
        Settle();
        Check(gtk_widget_get_allocated_width(rail.Widget()) == kHostRailWidth, "the column is not 64 wide");
        Check(gtk_widget_get_allocated_height(rail.Widget()) == gtk_widget_get_allocated_height(row), "the column is not as high as the window");
        // The four places by name and in their order, the one in front marked; the column holds none of them.
        int left = -1;
        for (const auto host : {Host::Buffer, Host::Capsule, Host::Mailbox, Host::Settings}) {
            auto* button = Find(bar.Widget(), "xsime-host-" + HostAction(host));
            Check(button && !Find(rail.Widget(), "xsime-host-" + HostAction(host)), "a place is missing, or stands in the column");
            Check(std::string(gtk_button_get_label(GTK_BUTTON(button))) == HostTitle(host), "a place does not show its name");
            Check(Spoken(button) == (host == Host::Mailbox ? "信箱" : "打开" + HostTitle(host)), "a place is not spoken");
            Check(Selected(button) == (host == Host::Mailbox), "the place in front is not the marked one");
            GtkAllocation box{};
            gtk_widget_get_allocation(button, &box);
            Check(box.x > left, "the places are out of order");
            left = box.x;
            gtk_button_clicked(GTK_BUTTON(button));
        }
        Check((opened == std::vector<Host>{Host::Buffer, Host::Capsule, Host::Settings}), "the place in front opened itself, or another did not open");
        auto* inbox = rail.PageButton("inbox");
        auto* chat = Find(rail.Widget(), "named-by-the-window");
        Check(inbox && chat == rail.PageButton("chat") && !rail.PageButton("mail"), "pages");
        Check(std::string(gtk_widget_get_name(inbox)) == "xsime-page-inbox", "the name of a page");
        Check(Selected(inbox) && !Selected(chat), "the page in front");
        gtk_button_clicked(GTK_BUTTON(chat));
        Check(page == "chat" && Selected(inbox), "a click chose by itself, or told nobody");
        rail.Select("chat");
        Check(Selected(chat) && !Selected(inbox), "selection did not move");
        rail.Badge("inbox", "9+", "收件，12 条未读");
        Check(Spoken(inbox) == "收件，12 条未读", "the count is not spoken");
        rail.Badge("inbox", "", "");
        Check(Spoken(inbox) == "收件", "the name did not come back");
        rail.Badge("nobody", "1", "x");
        // The button at the foot of the column, under the pages.
        rail.SetFoot("slider.horizontal.3", "管理信箱插件", [&] { ++foot; });
        Settle();
        auto* last = Find(rail.Widget(), "xsime-rail-foot");
        Check(last && Spoken(last) == "管理信箱插件", "the foot has no name");
        int ignored = 0, foot_y = 0, chat_y = 0;
        gtk_widget_translate_coordinates(last, rail.Widget(), 0, 0, &ignored, &foot_y);
        gtk_widget_translate_coordinates(chat, rail.Widget(), 0, 0, &ignored, &chat_y);
        Check(foot_y > chat_y && foot_y + 28 <= gtk_widget_get_allocated_height(rail.Widget()), "the foot is not at the foot");
        gtk_button_clicked(GTK_BUTTON(last));
        Check(foot == 1, "the foot told nobody");
        // A page kept its button when the same pages are shown again only if the window asks for it; themes never rebuild.
        rail.SetTheme("day"); rail.SetTheme("liquidGlass"); rail.SetTheme("unknown"); bar.SetTheme("day"); bar.SetTheme("unknown");
        Check(rail.PageButton("inbox") == inbox, "a theme replaced a button");
        Check(failure.empty(), "something failed");
        // More pages than the window is high: the one in front is brought into sight, and back.
        std::vector<HostRail::Page> many;
        for (int i = 0; i < 14; ++i) many.push_back({"p" + std::to_string(i), "页面", "tray", "", i == 10 ? "内置扩展" : ""});
        rail.SetPages(many);
        Settle();
        auto* scrolled = gtk_widget_get_ancestor(rail.PageButton("p0"), GTK_TYPE_SCROLLED_WINDOW);
        Check(scrolled && gtk_widget_get_allocated_width(rail.Widget()) == kHostRailWidth, "many pages widened the column");
        auto* position = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled));
        rail.Select("p13");
        Settle();
        Check(gtk_adjustment_get_value(position) > 0 &&
              gtk_adjustment_get_value(position) + gtk_adjustment_get_page_size(position) >= gtk_adjustment_get_upper(position) - 12,
              "the last page stayed out of sight");
        rail.Select("p0");
        Settle();
        Check(gtk_adjustment_get_value(position) == 0, "the first page stayed out of sight");
        // The window may go before the column does.
        gtk_widget_destroy(window);
        rail.Select("p0"); rail.SetPages({}); rail.Badge("p0", "1", ""); rail.SetTheme("night"); rail.SetFoot("tray", "x", {}); bar.SetTheme("night");
        Check(!rail.PageButton("p0"), "a button of a window that is gone");
        std::cout << "Host rail: four named places in a row, the one in front, a 64 px column of pages, counts, the foot, themes and a window that goes first passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: host rail: " << error.what() << "\n";
        return 1;
    }
}
