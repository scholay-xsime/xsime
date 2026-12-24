#pragma once
#include "lexicon_core.hpp"
#include "private_files.hpp"
#include <filesystem>

namespace rimes::lexicon {
// The product's own folder of learned words and records:
//   <root>/<dictionary>.userdb       Rime's user dictionary, only looked at
//   <root>/lexicon-review/...        the records, same names as on the Mac
//   <root>/tmp/lexicon/<id>.*        one request from Settings and its files
class Storage {
public:
    explicit Storage(std::filesystem::path root) : root_(std::move(root)) {}
    const std::filesystem::path& Root() const { return root_; }

    // nullopt only when the file does not exist. A refused file throws, so that
    // a record which cannot be read is never replaced by a new one.
    std::optional<std::string> Read(const std::string& path, std::size_t limit) const;
    std::vector<std::string> List(const std::string& directory) const;
    void Write(const FileWrite& file) const;
    void Write(const std::vector<FileWrite>& files) const { for (const auto& file : files) Write(file); }
    void Remove(const std::string& path) const;
    std::optional<StateHeader> Header(const std::string& dictionary) const;
    // For the window: records that cannot be read are left out, as on the Mac.
    FileReader Reader() const;

    bool HasDictionary(const std::string& dictionary) const;

    std::filesystem::path TransferRoot() const { return root_ / "tmp" / "lexicon"; }
    runtime::PrivateDirectory Transfers() const { return runtime::PrivateDirectory(TransferRoot()); }
    void RemoveTransfers(const std::string& id) const noexcept;
    void RemoveOldTransfers() const noexcept; // what a killed process left behind

private:
    std::filesystem::path root_;
};
const Lexicon* FindLexicon(const std::string& dictionary); // nullptr: not one of ours
bool RequestID(const std::string& id);
LocalTime LocalTimeOf(double seconds);
std::string DayOf(double seconds);
double Now();
} // namespace rimes::lexicon
