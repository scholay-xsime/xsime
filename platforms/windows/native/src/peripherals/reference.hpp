#pragma once
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../../third_party/nlohmann/json.hpp"

// Bibliographic data of one resource and the six citation styles, the same
// text as CapsuleReferenceFormatter on the Mac.
namespace rimes::windows::peripherals::reference {
struct Named { const char* id; const char* title; const char* hint = ""; };
inline constexpr std::array<Named, 10> kFields = {{
    {"authors", "作者", "多个作者用 ; 分隔"}, {"year", "年份", "例如 2024"},
    {"container", "期刊 / 会议", "期刊名或会议名"}, {"publisher", "出版社 / 机构", "图书、报告必填"},
    {"volume", "卷", "可选"}, {"issue", "期", "可选"}, {"pages", "页码", "例如 12–25"},
    {"doi", "DOI", "例如 10.1000/xyz"}, {"url", "URL", "可选"}, {"isbn", "ISBN", "可选"}}};
inline constexpr std::array<Named, 4> kTypes = {{
    {"book", "图书"}, {"journalArticle", "期刊论文"}, {"conferencePaper", "会议论文"}, {"report", "报告"}}};
inline constexpr std::array<Named, 6> kStyles = {{
    {"gbt7714", "GB/T 7714"}, {"apa7", "APA 7"}, {"mla9", "MLA 9"},
    {"chicago-author-date", "Chicago A-D"}, {"vancouver", "Vancouver"}, {"ieee", "IEEE"}}};
inline std::string Trim(const std::string& text) {
  // As on the Mac: also the wide space of Chinese text and those of web pages.
  static constexpr std::string_view spaces[] = {" ", "\t", "\r", "\n", "\v", "\f", "\xC2\x85", "\xC2\xA0", "\xE1\x9A\x80",
      "\xE2\x80\x80", "\xE2\x80\x81", "\xE2\x80\x82", "\xE2\x80\x83", "\xE2\x80\x84", "\xE2\x80\x85", "\xE2\x80\x86", "\xE2\x80\x87",
      "\xE2\x80\x88", "\xE2\x80\x89", "\xE2\x80\x8A", "\xE2\x80\x8B", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE2\x80\xAF", "\xE2\x81\x9F", "\xE3\x80\x80"};
  std::string_view rest = text;
  for (bool again = true; again;) {
    again = false;
    for (const auto space : spaces) {
      if (rest.starts_with(space)) { rest.remove_prefix(space.size()); again = true; }
      if (rest.ends_with(space)) { rest.remove_suffix(space.size()); again = true; }
    }
  }
  return std::string(rest);
}
struct Reference {
  std::string type = "book";
  std::map<std::string, std::string> fields;
  std::string Get(const char* key) const {
    const auto found = fields.find(key);
    return found == fields.end() ? std::string{} : found->second;
  }
  bool Published() const { return type == "book" || type == "report"; }
  std::vector<std::string> Missing() const {
    std::vector<std::string> out;
    if (Trim(Get("authors")).empty()) out.push_back("作者");
    if (Trim(Get("year")).empty()) out.push_back("年份");
    if (Published() && Trim(Get("publisher")).empty()) out.push_back("出版社 / 机构");
    if (!Published() && Trim(Get("container")).empty()) out.push_back("期刊 / 会议");
    return out;
  }
};
inline Reference Read(const nlohmann::json& item) {
  Reference value;
  const auto found = item.find("reference");
  if (found == item.end() || !found->is_object()) return value;
  const auto type = found->value("type", "");
  for (const auto& known : kTypes) if (type == known.id) value.type = type;
  for (const auto& field : kFields)
    if (found->contains(field.id) && found->at(field.id).is_string()) value.fields[field.id] = found->at(field.id);
  return value;
}
inline nlohmann::json Write(const Reference& value) {
  nlohmann::json out{{"type", value.type}};
  for (const auto& field : kFields)
    if (!Trim(value.Get(field.id)).empty()) out[field.id] = value.Get(field.id);
  return out;
}
inline std::optional<std::string> Format(const std::string& raw_title, const Reference& value, std::string_view style) {
  const auto title = Trim(raw_title);
  if (title.empty() || !value.Missing().empty()) return {};
  std::string authors;
  const auto names = value.Get("authors");
  for (std::size_t start = 0; start <= names.size();) {
    const auto end = (std::min)(names.find(';', start), names.size());
    const auto name = Trim(names.substr(start, end - start));
    if (!name.empty()) authors += (authors.empty() ? "" : ", ") + name;
    start = end + 1;
  }
  if (authors.empty()) return {};
  const auto year = Trim(value.Get("year"));
  const auto source = value.Get(value.Published() ? "publisher" : "container");
  const auto issue = value.Get("issue"), pages = value.Get("pages");
  const auto detail = value.Get("volume") + (issue.empty() ? "" : "(" + issue + ")") + (pages.empty() ? "" : ": " + pages);
  auto locator = value.Get("doi");
  if (locator.empty()) locator = value.Get("url");
  else {
    constexpr std::string_view prefix = "https://doi.org/";
    for (auto at = locator.find(prefix); at != locator.npos; at = locator.find(prefix, at)) locator.erase(at, prefix.size());
    locator = std::string(prefix) + locator;
  }
  const auto suffix = locator.empty() ? std::string{} : " " + locator;
  const auto comma = detail.empty() ? std::string{} : ", " + detail;
  if (style == "gbt7714") {
    const char* mark = value.type == "book" ? "M" : value.type == "journalArticle" ? "J" : value.type == "conferencePaper" ? "C" : "R";
    return authors + ". " + title + "[" + mark + "]. " + source + ", " + year + comma + "." + suffix;
  }
  if (style == "apa7") return authors + ". (" + year + "). " + title + ". " + source + comma + "." + suffix;
  if (style == "mla9") return authors + ". \"" + title + ".\" " + source + ", " + year + comma + "." + suffix;
  if (style == "chicago-author-date") return authors + ". " + year + ". \"" + title + ".\" " + source + comma + "." + suffix;
  if (style == "vancouver")
    return authors + ". " + title + ". " + source + ". " + year + (detail.empty() ? "" : ";" + detail) + "." + suffix;
  if (style == "ieee") return authors + ", \"" + title + ",\" " + source + ", " + year + comma + "." + suffix;
  return {};
}
}  // namespace rimes::windows::peripherals::reference
