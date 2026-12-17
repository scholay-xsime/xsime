#pragma once
#include <stdexcept>
#include <string>

namespace rimes::mail {

enum class ErrorKind { Connection, Timeout, Authentication, Server, Protocol, MissingPassword, Input };

/// Every mail failure surfaces as one of these. `Describe()` is the user-facing
/// Chinese text and matches the macOS wording; `detail()` never contains a password.
class MailError : public std::runtime_error {
  public:
    MailError(ErrorKind kind, std::string detail)
        : std::runtime_error(detail), kind_(kind), detail_(std::move(detail)) {}
    ErrorKind kind() const { return kind_; }
    const std::string& detail() const { return detail_; }
    std::string Describe() const {
        switch (kind_) {
        case ErrorKind::Connection: return "连不上邮件服务器：" + detail_;
        case ErrorKind::Timeout:
            return "邮件服务器在" + detail_ + "时没有响应（超时）。如果是 Gmail，请确认代理可用。";
        case ErrorKind::Authentication:
            return "登录被拒绝：" + detail_ +
                   "。请确认使用的是邮箱网页里生成的授权码 / 应用专用密码，而不是登录密码。";
        case ErrorKind::Server: return "服务器返回错误：" + detail_;
        case ErrorKind::Protocol: return "无法理解服务器响应：" + detail_;
        case ErrorKind::MissingPassword: return "系统密码库里没有这个账户的授权码，请重新填写。";
        case ErrorKind::Input: return detail_;
        }
        return detail_;
    }

  private:
    ErrorKind kind_;
    std::string detail_;
};

} // namespace rimes::mail
