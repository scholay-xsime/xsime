#pragma once
#include "lexicon_task.hpp"
#include <rime_api.h>
#include <rime_levers_api.h>

namespace rimes::lexicon {
// librime without a session: only its own user dictionary functions.
class RimeDictionaries : public Dictionaries {
public:
    RimeDictionaries(const std::string& shared, const std::string& user, const std::string& log);
    ~RimeDictionaries() override;
    int Export(const std::string& dictionary, const std::filesystem::path& file) override;
    int Import(const std::string& dictionary, const std::filesystem::path& file) override;
    bool Restore(const std::filesystem::path& snapshot) override;
private:
    RimeApi* api_ = nullptr;
    RimeLeversApi* levers_ = nullptr;
};
} // namespace rimes::lexicon
