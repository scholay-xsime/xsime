#include "rime_dictionaries.hpp"

namespace rimes::lexicon {
RimeDictionaries::RimeDictionaries(const std::string& shared, const std::string& user, const std::string& log) {
    api_ = rime_get_api();
    if (!api_ || !api_->setup || !api_->deployer_initialize || !api_->run_task || !api_->finalize || !api_->find_module)
        throw Failure(Error::EngineUnavailable);
    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = shared.c_str();
    traits.user_data_dir = user.c_str();
    traits.log_dir = log.c_str();
    traits.distribution_name = "RIMES";
    traits.distribution_code_name = "rimes";
    traits.distribution_version = RIMES_DISTRIBUTION_VERSION;
    traits.app_name = "rime.rimes.linux.lexicon";
    traits.min_log_level = 2;
    api_->setup(&traits);
    api_->deployer_initialize(&traits);
    // Reads the installation's identity, which new user dictionaries carry.
    api_->run_task("installation_update");
    auto* module = api_->find_module("levers");
    levers_ = module && module->get_api ? reinterpret_cast<RimeLeversApi*>(module->get_api()) : nullptr;
    if (!levers_ || !levers_->export_user_dict || !levers_->import_user_dict || !levers_->restore_user_dict)
        throw Failure(Error::EngineUnavailable);
}
RimeDictionaries::~RimeDictionaries() { api_->finalize(); }
int RimeDictionaries::Export(const std::string& dictionary, const std::filesystem::path& file) {
    return levers_->export_user_dict(dictionary.c_str(), file.c_str());
}
int RimeDictionaries::Import(const std::string& dictionary, const std::filesystem::path& file) {
    return levers_->import_user_dict(dictionary.c_str(), file.c_str());
}
bool RimeDictionaries::Restore(const std::filesystem::path& snapshot) {
    return levers_->restore_user_dict(snapshot.c_str()) != False;
}
} // namespace rimes::lexicon
