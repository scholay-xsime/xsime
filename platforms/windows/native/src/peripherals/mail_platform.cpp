// MailCore headers first: <windows.h> defines a SendMessage macro.
#include "mail_platform.hpp"

#include "charset.hpp"
#include "mail_service.hpp"
#include "text_util.hpp"

#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <schannel.h>
#include <security.h>
#include <sspi.h>
#include <wincred.h>
#include <windns.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "../workbench/provider.hpp"

namespace rimes::windows::peripherals::mail {
namespace {
using rimes::mail::ErrorKind;
using rimes::mail::MailError;

std::string Environment(const wchar_t* name) {
  wchar_t value[2048]{};
  const DWORD length = GetEnvironmentVariableW(name, value, 2048);
  if (length == 0 || length >= 2048) return {};
  try {
    return workbench::Utf8(std::wstring(value, length));
  } catch (...) {
    return {};
  }
}

std::string SystemProxyText() {
  WINHTTP_CURRENT_USER_IE_PROXY_CONFIG config{};
  if (!WinHttpGetIEProxyConfigForCurrentUser(&config)) return {};
  std::string text;
  if (config.lpszProxy) {
    try {
      text = workbench::Utf8(config.lpszProxy);
    } catch (...) {
    }
  }
  for (auto* value : {config.lpszProxy, config.lpszProxyBypass,
                      config.lpszAutoConfigUrl})
    if (value) GlobalFree(value);
  return text;
}

std::optional<Proxy> ProxyFromEnvironment() {
  if (!Environment(L"RIMES_MAIL_NO_PROXY").empty()) return std::nullopt;
  for (const wchar_t* name : {L"RIMES_MAIL_PROXY", L"ALL_PROXY", L"all_proxy",
                              L"HTTPS_PROXY", L"https_proxy"}) {
    if (auto proxy = ParseProxy(Environment(name))) return proxy;
  }
  return ParseProxy(SystemProxyText());
}

std::string SocketError(int code) {
  switch (code) {
    case WSAECONNREFUSED: return "端口拒绝连接";
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH: return "网络不可达";
    case WSAECONNRESET: return "连接被重置";
    case WSAHOST_NOT_FOUND:
    case WSANO_DATA: return "域名解析失败";
    default: return "无法连接（错误 " + std::to_string(code) + "）";
  }
}

void EnsureWinsock() {
  static std::once_flag once;
  static int status = 0;
  std::call_once(once, [] {
    WSADATA data{};
    status = WSAStartup(MAKEWORD(2, 2), &data);
  });
  if (status != 0) throw MailError(ErrorKind::Connection, "网络组件不可用");
}

class Socket {
 public:
  Socket() = default;
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;
  ~Socket() { Close(); }
  void Close() {
    if (handle_ != INVALID_SOCKET) {
      closesocket(handle_);
      handle_ = INVALID_SOCKET;
    }
  }
  SOCKET Get() const { return handle_; }
  bool Open() const { return handle_ != INVALID_SOCKET; }

  void Connect(const std::string& host, std::uint16_t port, int timeout_ms) {
    EnsureWinsock();
    Close();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* results = nullptr;
    const auto service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &results) != 0)
      throw MailError(ErrorKind::Connection, "域名解析失败（" + host + "）");
    std::string last = "无法连接";
    bool timed_out = false;
    for (auto* entry = results; entry; entry = entry->ai_next) {
      SOCKET s = socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
      if (s == INVALID_SOCKET) continue;
      u_long nonblocking = 1;
      ioctlsocket(s, FIONBIO, &nonblocking);
      int result = connect(s, entry->ai_addr, static_cast<int>(entry->ai_addrlen));
      if (result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set writable{}, failed{};
        writable.fd_count = 1;
        writable.fd_array[0] = s;
        failed.fd_count = 1;
        failed.fd_array[0] = s;
        timeval limit{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        const int ready = select(0, nullptr, &writable, &failed, &limit);
        if (ready == 0) {
          timed_out = true;
          closesocket(s);
          continue;
        }
        int error = 0;
        int length = sizeof error;
        getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length);
        if (ready > 0 && writable.fd_count == 1 && error == 0) result = 0;
        else last = SocketError(error ? error : WSAECONNREFUSED);
      } else if (result == SOCKET_ERROR) {
        last = SocketError(WSAGetLastError());
      }
      if (result == 0) {
        nonblocking = 0;
        ioctlsocket(s, FIONBIO, &nonblocking);
        const DWORD ms = static_cast<DWORD>(timeout_ms);
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof ms);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms), sizeof ms);
        freeaddrinfo(results);
        handle_ = s;
        return;
      }
      closesocket(s);
    }
    freeaddrinfo(results);
    if (timed_out) throw MailError(ErrorKind::Timeout, "连接");
    throw MailError(ErrorKind::Connection, last);
  }

  void Send(const char* data, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
      const int chunk = static_cast<int>((std::min)(size - sent, std::size_t{1} << 20));
      const int count = send(handle_, data + sent, chunk, 0);
      if (count == SOCKET_ERROR || count <= 0) {
        if (WSAGetLastError() == WSAETIMEDOUT) throw MailError(ErrorKind::Timeout, "发送");
        throw MailError(ErrorKind::Connection, "发送失败");
      }
      sent += static_cast<std::size_t>(count);
    }
  }
  void Send(const std::string& data) { Send(data.data(), data.size()); }

  // Appends at least one byte; returns false when the peer closed the stream.
  bool Receive(std::string& buffer) {
    char chunk[16384];
    const int count = recv(handle_, chunk, static_cast<int>(sizeof chunk), 0);
    if (count == SOCKET_ERROR) {
      if (WSAGetLastError() == WSAETIMEDOUT) throw MailError(ErrorKind::Timeout, "读取");
      throw MailError(ErrorKind::Connection, "连接中断");
    }
    if (count == 0) return false;
    buffer.append(chunk, static_cast<std::size_t>(count));
    return true;
  }

  std::string ReceiveExactly(std::size_t size) {
    std::string data;
    while (data.size() < size) {
      char byte = 0;
      const int count = recv(handle_, &byte, 1, 0);
      if (count == SOCKET_ERROR && WSAGetLastError() == WSAETIMEDOUT)
        throw MailError(ErrorKind::Timeout, "代理握手");
      if (count <= 0) throw MailError(ErrorKind::Connection, "代理连接中断");
      data.push_back(byte);
    }
    return data;
  }

 private:
  SOCKET handle_ = INVALID_SOCKET;
};

void Tunnel(Socket& socket, const Proxy& proxy, const std::string& host, std::uint16_t port) {
  if (proxy.kind == "http") {
    const auto target = host + ":" + std::to_string(port);
    socket.Send("CONNECT " + target + " HTTP/1.1\r\nHost: " + target + "\r\n\r\n");
    std::string reply;
    while (reply.find("\r\n\r\n") == std::string::npos) {
      if (reply.size() > 8192) throw MailError(ErrorKind::Connection, "代理响应过长");
      reply += socket.ReceiveExactly(1);
    }
    if (reply.compare(0, 12, "HTTP/1.1 200") != 0 && reply.compare(0, 12, "HTTP/1.0 200") != 0)
      throw MailError(ErrorKind::Connection, "代理拒绝连接：" + reply.substr(0, reply.find("\r\n")));
    return;
  }
  if (host.size() > 255) throw MailError(ErrorKind::Connection, "主机名过长");
  socket.Send(std::string("\x05\x01\x00", 3));
  const std::string method = socket.ReceiveExactly(2);
  if (method[0] != 5 || method[1] != 0)
    throw MailError(ErrorKind::Connection, "SOCKS5 代理需要认证");
  std::string request("\x05\x01\x00\x03", 4);
  request.push_back(static_cast<char>(host.size()));
  request += host;
  request.push_back(static_cast<char>((port >> 8) & 0xFF));
  request.push_back(static_cast<char>(port & 0xFF));
  socket.Send(request);
  const std::string head = socket.ReceiveExactly(4);
  if (head[1] != 0)
    throw MailError(ErrorKind::Connection,
                    "SOCKS5 代理拒绝连接（" + std::to_string(static_cast<int>(head[1])) + "）");
  std::size_t rest = 2;
  if (head[3] == 1) rest += 4;
  else if (head[3] == 4) rest += 16;
  else if (head[3] == 3) rest += static_cast<unsigned char>(socket.ReceiveExactly(1)[0]);
  socket.ReceiveExactly(rest);
}

std::string TlsFailure(SECURITY_STATUS status) {
  switch (status) {
    case SEC_E_UNTRUSTED_ROOT:
      return "TLS 证书无效（不受信任的根证书）";
    case SEC_E_WRONG_PRINCIPAL:
    case CERT_E_CN_NO_MATCH:
      return "TLS 证书无效（证书与服务器名称不符）";
    case SEC_E_CERT_EXPIRED:
    case CERT_E_EXPIRED:
      return "TLS 证书无效（证书已过期）";
    case SEC_E_CERT_UNKNOWN:
    case CERT_E_UNTRUSTEDROOT:
    case CERT_E_CHAINING:
      return "TLS 证书无效（无法验证证书链）";
    case SEC_E_ALGORITHM_MISMATCH:
      return "TLS 握手失败（服务器不支持 TLS 1.2）";
    default: {
      char code[16]{};
      snprintf(code, sizeof code, "%08lX", static_cast<unsigned long>(status));
      return std::string("TLS 握手失败（0x") + code + "）";
    }
  }
}

class SchannelTransport final : public rimes::mail::Transport {
 public:
  SchannelTransport() = default;
  SchannelTransport(const SchannelTransport&) = delete;
  SchannelTransport& operator=(const SchannelTransport&) = delete;
  ~SchannelTransport() override { Close(); }

  void Connect(const std::string& host, std::uint16_t port,
               std::chrono::milliseconds timeout) override {
    Close();
    const int timeout_ms = static_cast<int>((std::min)(timeout.count(), static_cast<long long>(600000)));
    const auto proxy = ProxyFromEnvironment();
    if (proxy) {
      socket_.Connect(proxy->host, proxy->port, timeout_ms);
      Tunnel(socket_, *proxy, host, port);
    } else {
      socket_.Connect(host, port, timeout_ms);
    }
    try {
      target_ = workbench::Wide(host);
    } catch (...) {
      throw MailError(ErrorKind::Input, "服务器名称无效");
    }
    Handshake();
  }

  std::size_t Read(char* data, std::size_t size) override {
    if (!context_open_) throw MailError(ErrorKind::Connection, "连接已关闭");
    while (plain_.empty()) {
      if (incoming_.empty() || need_more_) {
        if (!socket_.Receive(incoming_)) throw MailError(ErrorKind::Connection, "服务器关闭了连接");
        need_more_ = false;
      }
      Decrypt();
    }
    const std::size_t count = (std::min)(size, plain_.size());
    std::memcpy(data, plain_.data(), count);
    plain_.erase(0, count);
    return count;
  }

  void Write(std::string_view data) override {
    if (!context_open_) throw MailError(ErrorKind::Connection, "连接已关闭");
    std::size_t offset = 0;
    std::vector<char> message(sizes_.cbHeader + sizes_.cbMaximumMessage + sizes_.cbTrailer);
    while (offset < data.size()) {
      const auto length = static_cast<unsigned long>(
          (std::min)(data.size() - offset, static_cast<std::size_t>(sizes_.cbMaximumMessage)));
      std::memcpy(message.data() + sizes_.cbHeader, data.data() + offset, length);
      SecBuffer buffers[4]{};
      buffers[0] = {sizes_.cbHeader, SECBUFFER_STREAM_HEADER, message.data()};
      buffers[1] = {length, SECBUFFER_DATA, message.data() + sizes_.cbHeader};
      buffers[2] = {sizes_.cbTrailer, SECBUFFER_STREAM_TRAILER,
                    message.data() + sizes_.cbHeader + length};
      buffers[3] = {0, SECBUFFER_EMPTY, nullptr};
      SecBufferDesc description{SECBUFFER_VERSION, 4, buffers};
      const auto status = EncryptMessage(&context_, 0, &description, 0);
      if (status != SEC_E_OK) throw MailError(ErrorKind::Connection, "加密失败");
      socket_.Send(message.data(),
                   static_cast<std::size_t>(buffers[0].cbBuffer) + buffers[1].cbBuffer +
                       buffers[2].cbBuffer);
      offset += length;
    }
  }

  void Close() override {
    if (context_open_ && socket_.Open()) {
      // Best-effort close_notify; never block on the reply.
      DWORD type = SCHANNEL_SHUTDOWN;
      SecBuffer token{sizeof type, SECBUFFER_TOKEN, &type};
      SecBufferDesc control{SECBUFFER_VERSION, 1, &token};
      if (ApplyControlToken(&context_, &control) == SEC_E_OK) {
        SecBuffer out{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc output{SECBUFFER_VERSION, 1, &out};
        DWORD attributes = 0;
        const auto status = InitializeSecurityContextW(
            &credentials_, &context_, target_.data(), kFlags, 0, 0, nullptr, 0, nullptr,
            &output, &attributes, nullptr);
        if ((status == SEC_E_OK || status == SEC_I_CONTEXT_EXPIRED) && out.pvBuffer && out.cbBuffer) {
          try {
            socket_.Send(static_cast<const char*>(out.pvBuffer), out.cbBuffer);
          } catch (...) {
          }
        }
        if (out.pvBuffer) FreeContextBuffer(out.pvBuffer);
      }
    }
    if (context_open_) {
      DeleteSecurityContext(&context_);
      context_open_ = false;
    }
    if (credentials_open_) {
      FreeCredentialsHandle(&credentials_);
      credentials_open_ = false;
    }
    socket_.Close();
    incoming_.clear();
    plain_.clear();
    need_more_ = false;
  }

 private:
  static constexpr unsigned long kFlags =
      ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
      ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM | ISC_REQ_EXTENDED_ERROR;

  void SendToken(SecBuffer& out) {
    if (out.pvBuffer && out.cbBuffer) {
      const std::string bytes(static_cast<const char*>(out.pvBuffer), out.cbBuffer);
      FreeContextBuffer(out.pvBuffer);
      out.pvBuffer = nullptr;
      socket_.Send(bytes);
    } else if (out.pvBuffer) {
      FreeContextBuffer(out.pvBuffer);
      out.pvBuffer = nullptr;
    }
  }

  void Handshake() {
    SCHANNEL_CRED credential{};
    credential.dwVersion = SCHANNEL_CRED_VERSION;
    credential.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    // Default chain and host-name validation; no client certificate.
    credential.dwFlags = SCH_CRED_AUTO_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS |
                         SCH_USE_STRONG_CRYPTO;
    wchar_t package[] = UNISP_NAME_W;
    TimeStamp expiry{};
    auto status = AcquireCredentialsHandleW(nullptr, package, SECPKG_CRED_OUTBOUND, nullptr,
                                            &credential, nullptr, nullptr, &credentials_, &expiry);
    if (status != SEC_E_OK) throw MailError(ErrorKind::Connection, TlsFailure(status));
    credentials_open_ = true;

    DWORD attributes = 0;
    SecBuffer out{0, SECBUFFER_TOKEN, nullptr};
    SecBufferDesc output{SECBUFFER_VERSION, 1, &out};
    status = InitializeSecurityContextW(&credentials_, nullptr, target_.data(), kFlags, 0, 0,
                                        nullptr, 0, &context_, &output, &attributes, &expiry);
    if (status != SEC_I_CONTINUE_NEEDED) {
      if (out.pvBuffer) FreeContextBuffer(out.pvBuffer);
      throw MailError(ErrorKind::Connection, TlsFailure(status));
    }
    context_open_ = true;
    SendToken(out);

    incoming_.clear();
    bool read = true;
    for (int rounds = 0; rounds < 64; ++rounds) {
      if (read) {
        if (!socket_.Receive(incoming_))
          throw MailError(ErrorKind::Connection, "TLS 握手时服务器关闭了连接");
      }
      read = true;
      SecBuffer in[2]{};
      in[0] = {static_cast<unsigned long>(incoming_.size()), SECBUFFER_TOKEN, incoming_.data()};
      in[1] = {0, SECBUFFER_EMPTY, nullptr};
      SecBufferDesc input{SECBUFFER_VERSION, 2, in};
      out = {0, SECBUFFER_TOKEN, nullptr};
      status = InitializeSecurityContextW(&credentials_, &context_, target_.data(), kFlags, 0, 0,
                                          &input, 0, nullptr, &output, &attributes, &expiry);
      if (status == SEC_E_INCOMPLETE_MESSAGE) {
        if (out.pvBuffer) FreeContextBuffer(out.pvBuffer);
        continue;  // keep the partial record, read more
      }
      if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED ||
          (FAILED(status) && (attributes & ISC_RET_EXTENDED_ERROR))) {
        SendToken(out);
      } else if (out.pvBuffer) {
        FreeContextBuffer(out.pvBuffer);
      }
      if (FAILED(status)) throw MailError(ErrorKind::Connection, TlsFailure(status));
      // Unprocessed bytes belong to the next handshake message or, after
      // SEC_E_OK, to the first application record.
      if (in[1].BufferType == SECBUFFER_EXTRA && in[1].cbBuffer > 0)
        incoming_ = incoming_.substr(incoming_.size() - in[1].cbBuffer);
      else
        incoming_.clear();
      if (status == SEC_E_OK) {
        status = QueryContextAttributesW(&context_, SECPKG_ATTR_STREAM_SIZES, &sizes_);
        if (status != SEC_E_OK) throw MailError(ErrorKind::Connection, TlsFailure(status));
        return;
      }
      if (status == SEC_I_INCOMPLETE_CREDENTIALS) {
        // A server asked for a client certificate: continue anonymously.
        read = false;
        continue;
      }
      read = incoming_.empty();
    }
    throw MailError(ErrorKind::Protocol, "TLS 握手未完成");
  }

  void Decrypt() {
    SecBuffer buffers[4]{};
    buffers[0] = {static_cast<unsigned long>(incoming_.size()), SECBUFFER_DATA, incoming_.data()};
    buffers[1] = {0, SECBUFFER_EMPTY, nullptr};
    buffers[2] = {0, SECBUFFER_EMPTY, nullptr};
    buffers[3] = {0, SECBUFFER_EMPTY, nullptr};
    SecBufferDesc description{SECBUFFER_VERSION, 4, buffers};
    const auto status = DecryptMessage(&context_, &description, 0, nullptr);
    if (status == SEC_E_INCOMPLETE_MESSAGE) {
      need_more_ = true;
      return;
    }
    if (status == SEC_I_CONTEXT_EXPIRED) {
      incoming_.clear();
      throw MailError(ErrorKind::Connection, "服务器关闭了连接");
    }
    if (status != SEC_E_OK && status != SEC_I_RENEGOTIATE)
      throw MailError(ErrorKind::Connection, "解密失败");
    std::string extra;
    for (const auto& buffer : buffers) {
      if (buffer.BufferType == SECBUFFER_DATA && buffer.cbBuffer)
        plain_.append(static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer);
      else if (buffer.BufferType == SECBUFFER_EXTRA && buffer.cbBuffer)
        extra.assign(static_cast<const char*>(buffer.pvBuffer), buffer.cbBuffer);
    }
    incoming_ = std::move(extra);
    // TLS 1.2 renegotiation is refused; mail servers do not need it.
    if (status == SEC_I_RENEGOTIATE)
      throw MailError(ErrorKind::Protocol, "服务器要求重新协商 TLS");
  }

  Socket socket_;
  std::wstring target_;
  CredHandle credentials_{};
  CtxtHandle context_{};
  bool credentials_open_ = false, context_open_ = false, need_more_ = false;
  SecPkgContext_StreamSizes sizes_{};
  std::string incoming_, plain_;
};

std::wstring CredentialTarget(const std::string& account_id) {
  return L"XSIME Mail/" + workbench::Wide(account_id);
}

class CredentialManagerStore final : public rimes::mail::SecretStore {
 public:
  void Save(const std::string& account_id, const std::string& address,
            const std::string& secret) override {
    if (secret.size() > static_cast<std::size_t>(CRED_MAX_CREDENTIAL_BLOB_SIZE))
      throw MailError(ErrorKind::Input, "授权码过长");
    auto target = CredentialTarget(account_id);
    auto user = workbench::Wide(address);
    std::wstring comment = L"犀术IME 邮箱授权码";
    std::vector<BYTE> blob(secret.begin(), secret.end());
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = target.data();
    credential.Comment = comment.data();
    credential.CredentialBlobSize = static_cast<DWORD>(blob.size());
    credential.CredentialBlob = blob.data();
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = user.data();
    const BOOL ok = CredWriteW(&credential, 0);
    SecureZeroMemory(blob.data(), blob.size());
    if (!ok)
      throw MailError(ErrorKind::Input, "无法写入 Windows 凭据管理器（错误 " +
                                            std::to_string(GetLastError()) + "）");
  }
  std::optional<std::string> Load(const std::string& account_id) override {
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(CredentialTarget(account_id).c_str(), CRED_TYPE_GENERIC, 0, &credential))
      return std::nullopt;
    std::string secret;
    if (credential->CredentialBlob && credential->CredentialBlobSize)
      secret.assign(reinterpret_cast<const char*>(credential->CredentialBlob),
                    credential->CredentialBlobSize);
    CredFree(credential);
    if (secret.empty()) return std::nullopt;
    return secret;
  }
  void Remove(const std::string& account_id) override {
    CredDeleteW(CredentialTarget(account_id).c_str(), CRED_TYPE_GENERIC, 0);
  }
};
}  // namespace

std::optional<Proxy> ParseProxy(const std::string& raw) {
  std::string value(rimes::mail::Trim(raw));
  if (value.empty()) return std::nullopt;
  // Internet Options per-protocol form: prefer https, then socks, then http.
  if (value.find('=') != std::string::npos) {
    std::string https, socks, http;
    std::size_t start = 0;
    while (start <= value.size()) {
      const auto end = value.find_first_of("; ", start);
      const auto part = value.substr(start, end == std::string::npos ? std::string::npos : end - start);
      const auto equals = part.find('=');
      if (equals != std::string::npos) {
        const auto scheme = rimes::mail::Lower(part.substr(0, equals));
        const auto address = part.substr(equals + 1);
        if (scheme == "https") https = address;
        else if (scheme == "socks") socks = address;
        else if (scheme == "http") http = address;
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
    if (!https.empty()) return ParseProxy("http://" + https);
    if (!socks.empty()) return ParseProxy("socks5://" + socks);
    if (!http.empty()) return ParseProxy("http://" + http);
    return std::nullopt;
  }
  Proxy proxy;
  std::string url = value;
  const auto lower = rimes::mail::Lower(url);
  if (rimes::mail::StartsWith(lower, "socks5h://") || rimes::mail::StartsWith(lower, "socks5://") ||
      rimes::mail::StartsWith(lower, "socks://")) {
    proxy.kind = "socks5";
    url = url.substr(url.find("://") + 3);
  } else if (rimes::mail::StartsWith(lower, "http://")) {
    proxy.kind = "http";
    url = url.substr(7);
  } else if (lower.find("://") != std::string::npos) {
    return std::nullopt;
  } else {
    proxy.kind = "http";  // bare "host:port" as Internet Options stores it
  }
  if (const auto at = url.rfind('@'); at != std::string::npos) url = url.substr(at + 1);
  if (const auto slash = url.find('/'); slash != std::string::npos) url.resize(slash);
  const auto colon = url.rfind(':');
  if (colon == std::string::npos || colon == 0) return std::nullopt;
  proxy.host = url.substr(0, colon);
  if (proxy.host.size() > 2 && proxy.host.front() == '[' && proxy.host.back() == ']')
    proxy.host = proxy.host.substr(1, proxy.host.size() - 2);
  const auto digits = url.substr(colon + 1);
  if (digits.empty() || digits.size() > 5 ||
      !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }))
    return std::nullopt;
  const int port = std::stoi(digits);
  if (port <= 0 || port > 65535) return std::nullopt;
  proxy.port = static_cast<std::uint16_t>(port);
  return proxy;
}

std::unique_ptr<rimes::mail::Transport> MakeTransport() {
  return std::make_unique<SchannelTransport>();
}

rimes::mail::TransportFactory TransportFactory() {
  return [] { return MakeTransport(); };
}

std::shared_ptr<rimes::mail::SecretStore> CredentialStore() {
  return std::make_shared<CredentialManagerStore>();
}

rimes::mail::MxResolver SystemMxResolver() {
  return [](const std::string& domain, std::chrono::milliseconds) {
    std::vector<std::string> hosts;
    std::wstring name;
    try {
      name = workbench::Wide(domain);
    } catch (...) {
      return hosts;
    }
    PDNS_RECORDW records = nullptr;
    if (DnsQuery_W(name.c_str(), DNS_TYPE_MX, DNS_QUERY_STANDARD, nullptr, &records, nullptr) != 0)
      return hosts;
    for (auto* record = records; record; record = record->pNext) {
      if (record->wType != DNS_TYPE_MX || record->Flags.S.Section != static_cast<DWORD>(DnsSectionAnswer) ||
          !record->Data.MX.pNameExchange)
        continue;
      try {
        hosts.push_back(workbench::Utf8(record->Data.MX.pNameExchange));
      } catch (...) {
      }
    }
    DnsRecordListFree(records, DnsFreeRecordList);
    return hosts;
  };
}

void InitializeMailCore() {
  static std::once_flag once;
  std::call_once(once, [] {
    rimes::mail::SetCharsetConverter(rimes::mail::Win32CharsetConverter());
  });
}

std::filesystem::path MailRoot(const std::filesystem::path& peripherals_root) {
  return peripherals_root / L"mail";
}

}  // namespace rimes::windows::peripherals::mail
