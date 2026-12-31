#pragma once
// Settings and the input method. A command names a private request file (see
// lexicon_task.hpp); the answer comes when the work is done.
//   {"op":"run","request":"<id>"}  ->  {"ok":true,"message":...,"count":...}
//   {"op":"check"}                 ->  the daily record, if one is due
namespace rimes::lexicon {
inline constexpr char kBusName[] = "org.scholay.XSIME.Lexicon";
inline constexpr char kBusPath[] = "/org/scholay/XSIME/Lexicon";
inline constexpr char kBusInterface[] = "org.scholay.XSIME.Lexicon1";
inline constexpr char kCapability[] = "lexicon.learning";
inline constexpr int kWorkTimeoutSeconds = 180, kReplyTimeoutSeconds = 240;
} // namespace rimes::lexicon
