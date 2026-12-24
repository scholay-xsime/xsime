#pragma once
namespace rimes::windows::core {
// The words that stay beside whatever an AI wrote for as long as it is shown
// (GB 45438-2025). macOS, iOS and Linux use the same ones.
inline constexpr wchar_t kAIGeneratedLabel[] = L"内容由 AI 生成";
}  // namespace rimes::windows::core
