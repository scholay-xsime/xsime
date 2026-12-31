#pragma once
#include "lexicon_host.hpp"

namespace rimes::desktop {
// 学习词回顾: words by the day they were learned, deletion with undo, scoring.
class LexiconReview {
public:
    explicit LexiconReview(LexiconHost& host);
    ~LexiconReview(); // also stops a running round of scoring
    void Show(const std::string& dictionary);
    void Refresh();
    GtkWidget* Window() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace rimes::desktop
