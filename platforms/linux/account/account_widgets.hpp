#pragma once
// What the pages of the account are made of.
#include "account_line.hpp"
#include "desktop.hpp"
#include <functional>

namespace rimes::account {
// On the drawing thread, soon.
void Later(std::function<void()> work);
GtkWidget* Text(const std::string& text, const char* style = nullptr);
std::string String(const Json& object, const char* name); // empty when there is none
// A title, what there is to say about it, and on the right what can be done.
GtkWidget* Entry(const std::string& title, const std::string& value, const std::string& detail, std::initializer_list<GtkWidget*> controls = {});
GtkWidget* Card(const std::string& title, const std::string& text, bool is_problem, std::initializer_list<GtkWidget*> buttons = {});
GtkWidget* Heading(const std::string& title);
GtkWidget* Question(GtkWindow* parent, const std::string& title, const std::string& text);
void Answer(GtkWidget* dialog, std::function<void(int)> answered);
void Tell(GtkWindow* parent, const std::string& title, const std::string& text);
void Confirm(GtkWindow* parent, const std::string& title, const std::string& text, const char* action, std::function<void()> agreed);
// A widget that may be destroyed while an answer is on its way.
class Weak {
public:
    explicit Weak(GtkWidget* widget) { g_weak_ref_init(&reference_, widget); }
    ~Weak() { g_weak_ref_clear(&reference_); }
    Weak(const Weak&) = delete;
    Weak& operator=(const Weak&) = delete;
    // On the drawing thread, where nothing else can destroy it meanwhile.
    GtkWidget* Get() {
        auto* object = g_weak_ref_get(&reference_);
        if (object) g_object_unref(object);
        return static_cast<GtkWidget*>(object);
    }
private:
    GWeakRef reference_;
};
} // namespace rimes::account
