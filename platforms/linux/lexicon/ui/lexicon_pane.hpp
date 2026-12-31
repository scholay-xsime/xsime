#pragma once
#include "lexicon_host.hpp"

namespace rimes::desktop {
// 设置 › 词库学习: the dictionaries and the consent to scoring.
class LexiconPane {
public:
    LexiconPane(GtkWindow* parent, LexiconHost& host, std::function<void(const std::string& dictionary)> review,
                std::function<void(const std::string&)> feedback);
    ~LexiconPane();
    GtkWidget* Widget() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace rimes::desktop
