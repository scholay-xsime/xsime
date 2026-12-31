#pragma once
#include "engine/rime_engine.hpp"
#include "configuration.hpp"
#include <memory>

namespace fcitx {
class RimesIme;
// 词库学习 inside the input method: the daily record, and what Settings asks
// for. librime is without its user dictionaries only while the child exports or
// imports; everything else happens in the child or in Settings.
class LexiconService {
public:
    LexiconService(RimesIme& ime, const rimes::linuxime::RimeEngineOptions& options);
    ~LexiconService();
    void Enable(bool enabled);
    void Configure(const rimes::runtime::Json& configuration);
    void KeyPressed(); // before the key reaches the engine
    void SessionProtected();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace fcitx
