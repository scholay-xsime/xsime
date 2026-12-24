#pragma once
#include <functional>
#include <optional>
#include <string>

#include "../plugin_core/reference_core.hpp"
#include "../ui/theme.hpp"
#include "provider.hpp"

// Reference (builtin.scholay): the AI names a search, Minicod finds papers, the
// AI writes one sentence that cites them. The rules are in reference_core.hpp.
namespace rimes::windows::workbench {
struct PaperAnswer { int status = 0; std::string body; };
// Nothing: no answer from the service at all.
using PaperSearch = std::function<std::optional<PaperAnswer>(const reference::HttpRequest&, const std::function<bool()>& cancelled)>;
std::optional<PaperAnswer> SearchPapers(const reference::HttpRequest&, const std::function<bool()>& cancelled);

// The key stays in the Windows Credential Manager and goes to Minicod only.
std::string LoadReferenceKey();
bool SaveReferenceKey(const std::string& key, std::string* error);  // empty removes it
void ShowReferenceKey(HWND owner, ui::ThemeId theme);

using TextGenerator = std::function<bool(const Settings&, const Generation&, const std::function<bool(const std::string&)>&,
    const std::function<bool()>&, std::string*)>;
// `job` names the connector; its source is the viewpoint. `status` gets each step in words.
bool WriteWithReferences(const TextGenerator&, const PaperSearch&, const Settings&, const Generation& job, std::string key,
    const std::function<bool(const std::string&)>& status, const std::function<bool()>& cancelled, std::string* text, std::string* error);
}  // namespace rimes::windows::workbench
