#pragma once
#include "capsule_protocol.hpp"
#include <functional>
#include <memory>
#include <gtk/gtk.h>
#include <nlohmann/json.hpp>
namespace rimes::capsule {
class ManagerWindow {
public:
    using Send = std::function<void(std::string)>;
    using CopyFile = std::function<void(const Record&)>;
    using CopyText = std::function<void(const std::string&)>;
    explicit ManagerWindow(Send send, bool preview = false, CopyFile file = {}, CopyText text = {}, std::function<void()> capture = {});
    ~ManagerWindow();
    void Apply(const Snapshot& snapshot);
    void ClipboardStatus(const std::string& status);
    // An item for the menu of a card, or null; what comes of it is told by the function given to it.
    using CardItem = std::function<GtkWidget*(const Card&, std::function<void(const std::string&)>)>;
    void OfferForCards(CardItem item);
    GtkWidget* Window() const;
    GtkWidget* Root() const;
    nlohmann::json PreviewGeometry() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
