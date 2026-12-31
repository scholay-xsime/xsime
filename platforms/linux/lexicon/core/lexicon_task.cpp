#include "lexicon_task.hpp"
#include <algorithm>

namespace rimes::lexicon {
namespace {
constexpr std::size_t kRequestLimit = 16 * 1024 * 1024;
constexpr const char* kKinds[] = {"daily", "capture", "delete", "undo", "import", "export"};
} // namespace

Request Request::Read(const Storage& storage, const std::string& id) {
    if (!RequestID(id)) throw Failure(Error::BadArgument, "request");
    const auto folder = storage.Transfers();
    const auto text = folder.Read(id + ".json", kRequestLimit);
    if (!text) throw Failure(Error::BadArgument, "request");
    const auto value = Json::parse(*text);
    Request request;
    request.id = id;
    const auto kind = value.at("kind").get<std::string>();
    for (std::size_t i = 1; i < std::size(kKinds); ++i) if (kind == kKinds[i]) request.kind = static_cast<Kind>(i);
    request.dictionary = value.at("dictionary").get<std::string>();
    if (request.kind == Kind::Daily || !FindLexicon(request.dictionary)) throw Failure(Error::BadArgument, "request");
    for (const auto& word : value.at("words")) request.words.push_back({word.at(0).get<std::string>(), word.at(1).get<std::string>()});
    request.round = value.at("round").get<std::string>();
    return request;
}
void Request::Save(const Storage& storage) const {
    auto list = Json::array();
    for (const auto& word : words) list.push_back({word.word, word.code});
    storage.Transfers().Write(id + ".json", Json{{"kind", kKinds[static_cast<std::size_t>(kind)]}, {"dictionary", dictionary},
                                                 {"words", list}, {"round", round}}.dump());
}

Task::Task(const Storage& storage, Request request, double now)
    : storage_(storage), request_(std::move(request)), now_(now), id_(runtime::RandomID()), lexicon_(FindLexicon(request_.dictionary)) {}
Task::~Task() { storage_.RemoveTransfers(id_); }
std::filesystem::path Task::Temporary(const std::string& name) const { return storage_.TransferRoot() / (id_ + name); }
std::optional<std::string> Task::State() const { return storage_.Read(Files(request_.dictionary).State(), kStateLimit); }

bool Task::Prepare() {
    const auto transfers = storage_.Transfers();
    storage_.RemoveOldTransfers();
    if (request_.kind == Request::Kind::Daily) {
        for (const auto& lexicon : MacLexicons()) {
            const bool present = storage_.HasDictionary(lexicon.dictionary);
            std::optional<StateHeader> header;
            // An unreadable record is reported by the capture itself.
            try { if (present) header = storage_.Header(lexicon.dictionary); } catch (const Failure&) {}
            if (CaptureDue(true, true, present, header, DayOf(now_))) due_.push_back(lexicon.dictionary);
        }
        return !due_.empty();
    }
    if (!lexicon_) throw Failure(Error::BadArgument, "dictionary");
    const bool present = storage_.HasDictionary(request_.dictionary);
    switch (request_.kind) {
    case Request::Kind::Capture:
        if (!present) throw Failure(Error::ExportFailed);
        due_ = {request_.dictionary};
        break;
    case Request::Kind::Delete:
        if (!present || request_.words.empty()) throw Failure(Error::NothingToDelete);
        break;
    case Request::Kind::Undo:
        undo_ = PlanUndo(request_.dictionary, request_.round,
                         storage_.Read(Files(request_.dictionary).Deletion(request_.round), kStateLimit));
        break;
    case Request::Kind::Import: {
        const auto text = transfers.Read(request_.id + kImportName, kTransferLimit);
        if (!text) throw Failure(Error::BadArgument, "file");
        transfer_ = ValidateTransfer(*text, request_.dictionary, lexicon_->name);
        // librime reads a snapshot only under this name.
        transfers.Write(id_ + (transfer_->snapshot ? ".userdb.txt" : ".import.tsv"), transfer_->text);
        break;
    }
    case Request::Kind::Export:
        if (!present) throw Failure(Error::TransferExportFailed);
        break;
    case Request::Kind::Daily: break;
    }
    return true;
}

Task::Exported Task::Export(Dictionaries& rime, const std::string& dictionary, const std::string& name) const {
    Exported result{dictionary, Temporary("." + name + ".tsv"), -1};
    result.count = rime.Export(dictionary, result.file);
    return result;
}
std::string Task::Text(const Exported& exported) const {
    if (exported.count < 0) throw Failure(Error::ExportFailed);
    std::optional<std::string> text;
    try { text = storage_.Transfers().Read(exported.file.filename().string(), kStateLimit); }
    catch (const std::exception&) { throw Failure(Error::ExportFailed); }
    if (!text) throw Failure(Error::ExportFailed);
    return *text;
}
int Task::Import(Dictionaries& rime, const std::string& text) const {
    const auto name = id_ + ".import.tsv";
    storage_.Transfers().Write(name, text);
    return rime.Import(request_.dictionary, storage_.TransferRoot() / name);
}

void Task::Backup(Dictionaries& rime) const {
    if (!storage_.HasDictionary(request_.dictionary)) return; // nothing learned yet
    const auto text = Text(Export(rime, request_.dictionary, "before"));
    const Files files(request_.dictionary);
    const auto existing = storage_.List(files.Backups());
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto name = DeletionID(now_, runtime::RandomID().substr(0, 4)) + ".tsv";
        if (std::find(existing.begin(), existing.end(), name) != existing.end()) continue;
        storage_.Write(FileWrite{files.Backups() + "/" + name, text});
        return;
    }
    throw Failure(Error::WriteFailed, files.Backups());
}
void Task::RemoveOldBackups() const {
    const Files files(request_.dictionary);
    try {
        for (const auto& name : BackupsToRemove(storage_.List(files.Backups()))) storage_.Remove(files.Backups() + "/" + name);
    } catch (const Failure&) {} // an old backup too many does no harm
}

void Task::Run(Dictionaries& rime) noexcept {
    try {
        switch (request_.kind) {
        case Request::Kind::Daily:
        case Request::Kind::Capture:
        case Request::Kind::Export:
            if (request_.kind == Request::Kind::Export) due_ = {request_.dictionary};
            for (const auto& dictionary : due_) captures_.push_back(Export(rime, dictionary, dictionary));
            break;
        case Request::Kind::Delete: {
            const auto before = Text(Export(rime, request_.dictionary, "before"));
            const Files files(request_.dictionary);
            const auto existing = storage_.List(files.Backups());
            for (int attempt = 0; attempt < 16 && !deletion_; ++attempt) {
                auto plan = PlanDeletion(request_.dictionary, request_.words, before, now_, runtime::RandomID().substr(0, 4));
                if (std::find(existing.begin(), existing.end(), *plan.round.backup_file) == existing.end()) deletion_ = std::move(plan);
            }
            if (!deletion_) throw Failure(Error::WriteFailed, files.Backups());
            storage_.Write(deletion_->backup);
            // Also the round, before the words go: if the computer stops here,
            // the person still finds this deletion and can undo it.
            storage_.Write(FileWrite{files.Deletion(deletion_->round.id), RoundText(deletion_->round)});
            (void)Import(rime, deletion_->import_text);
            after_ = Export(rime, request_.dictionary, "after"); // decides what was deleted
            break;
        }
        case Request::Kind::Undo:
            Backup(rime);
            if (Import(rime, undo_->import_text) < 0) throw Failure(Error::DeleteRejected);
            after_ = Export(rime, request_.dictionary, "after");
            break;
        case Request::Kind::Import:
            Backup(rime);
            if (transfer_->snapshot) imported_ = rime.Restore(Temporary(".userdb.txt")) ? static_cast<int>(transfer_->entries) : -1;
            else imported_ = rime.Import(request_.dictionary, Temporary(".import.tsv"));
            break;
        }
    } catch (...) { failure_ = std::current_exception(); }
}

Json Task::FinishCaptures() {
    std::size_t done = 0, added = 0, reused = 0;
    std::exception_ptr first;
    for (const auto& exported : captures_) {
        // One damaged record does not keep the other dictionaries from theirs.
        try {
            const Files files(exported.dictionary);
            const auto text = Text(exported);
            const auto day = DayOf(now_);
            const auto capture = CaptureDay(exported.dictionary, text, storage_.Read(files.State(), kStateLimit),
                                            storage_.Read(files.Day(day), kDayLimit), day, now_);
            storage_.Write(capture.writes);
            ++done; added += capture.added; reused += capture.reused;
        } catch (...) { if (!first) first = std::current_exception(); }
    }
    if (request_.kind == Request::Kind::Capture && first) std::rethrow_exception(first);
    return {{"ok", !first}, {"captured", done}, {"failed", captures_.size() - done}, {"added", added}, {"reused", reused}, {"message", ""}};
}
Json Task::Finish() {
    if (request_.Writes()) RemoveOldBackups();
    if (failure_) std::rethrow_exception(failure_);
    const Files files(request_.dictionary.empty() ? std::string("none") : request_.dictionary);
    switch (request_.kind) {
    case Request::Kind::Daily:
    case Request::Kind::Capture: return FinishCaptures();
    case Request::Kind::Delete: {
        const auto text = Text(*after_);
        std::optional<DeletionResult> result;
        try { result = FinishDeletion(*deletion_, text, State()); }
        catch (const Failure& error) {
            if (error.code == Error::DeleteRejected) storage_.Remove(files.Deletion(deletion_->round.id));
            throw;
        }
        storage_.Write(result->writes);
        return {{"ok", true}, {"count", result->round.words.size()}, {"round", result->round.id}, {"message", text::Deleted(*result)}};
    }
    case Request::Kind::Undo: {
        const auto result = FinishUndo(*undo_, Text(*after_), State(), now_);
        storage_.Write(result.writes);
        return {{"ok", true}, {"count", result.round.words.size()}, {"round", result.round.id}, {"message", text::Restored(result.round.words.size())}};
    }
    case Request::Kind::Import:
        if (imported_ < 0) throw Failure(Error::TransferImportFailed);
        return {{"ok", true}, {"count", imported_},
                {"message", std::string("已向") + lexicon_->name + "合并 " + std::to_string(imported_) + " 条学习记录。"}};
    case Request::Kind::Export: {
        if (captures_.empty() || captures_.front().count < 0) throw Failure(Error::TransferExportFailed);
        const auto result = ExportTransfer(Text(captures_.front()), captures_.front().count, request_.dictionary, lexicon_->name);
        storage_.Transfers().Write(request_.id + kExportName, result.text);
        return {{"ok", true}, {"count", result.entries},
                {"message", "已导出 " + std::to_string(result.entries) + " 条" + lexicon_->name + "记录。"}};
    }
    }
    throw Failure(Error::BadArgument, "request");
}
Json FailureResult(const std::exception& error) {
    // Only this module's own sentences may be shown; anything else can name a
    // path or repeat a file's bytes.
    const auto* known = dynamic_cast<const Failure*>(&error);
    return {{"ok", false}, {"message", known ? known->what() : "学习词库暂时无法处理，请稍后再试。"}};
}
} // namespace rimes::lexicon
