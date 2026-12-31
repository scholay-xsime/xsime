#pragma once
#include "lexicon_files.hpp"
#include <nlohmann/json.hpp>

// One piece of work on the learned words. The input method lets go of the user
// dictionaries only for Run(); reading, checking and the records come before
// and after it.
namespace rimes::lexicon {
using Json = nlohmann::json;

// What a person asked for in Settings. It names words, so it travels in a
// private file and never over the bus. Settings removes that file afterwards.
struct Request {
    enum class Kind { Daily, Capture, Delete, Undo, Import, Export };
    Kind kind = Kind::Daily;
    std::string id;         // names the private files; empty for the daily record
    std::string dictionary; // one of ours
    std::vector<Key> words;
    std::string round;

    bool Writes() const { return kind == Kind::Delete || kind == Kind::Undo || kind == Kind::Import; }
    static Request Read(const Storage& storage, const std::string& id);
    void Save(const Storage& storage) const;
};
inline constexpr char kImportName[] = ".tsv", kExportName[] = ".out.tsv"; // after the request's id

class Dictionaries {
public:
    virtual ~Dictionaries() = default;
    virtual int Export(const std::string& dictionary, const std::filesystem::path& file) = 0;
    virtual int Import(const std::string& dictionary, const std::filesystem::path& file) = 0;
    virtual bool Restore(const std::filesystem::path& snapshot) = 0;
};

class Task {
public:
    Task(const Storage& storage, Request request, double now = Now());
    ~Task();
    bool Prepare();                         // false: there is nothing to do
    void Run(Dictionaries& rime) noexcept;  // a failure is kept for Finish
    Json Finish();                          // counts and a sentence, never words
private:
    struct Exported { std::string dictionary; std::filesystem::path file; int count = -1; };
    std::filesystem::path Temporary(const std::string& name) const;
    std::string Text(const Exported& exported) const;
    Exported Export(Dictionaries& rime, const std::string& dictionary, const std::string& name) const;
    int Import(Dictionaries& rime, const std::string& text) const;
    void Backup(Dictionaries& rime) const; // before words are merged in
    void RemoveOldBackups() const;
    Json FinishCaptures();
    std::optional<std::string> State() const;

    const Storage& storage_;
    Request request_;
    double now_;
    std::string id_;
    const Lexicon* lexicon_ = nullptr;
    std::vector<std::string> due_;
    std::vector<Exported> captures_;
    std::optional<Exported> after_;
    std::optional<DeletionPlan> deletion_;
    std::optional<UndoPlan> undo_;
    std::optional<Transfer> transfer_;
    int imported_ = -1;
    std::exception_ptr failure_;
};
Json FailureResult(const std::exception& error);
} // namespace rimes::lexicon
