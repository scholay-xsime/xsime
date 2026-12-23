import Foundation

public struct ProviderConfiguration: Codable, Identifiable, Equatable {
    public var id: UUID
    public var name: String
    public var baseURL: String
    public var model: String
    public init(id: UUID = UUID(), name: String = "", baseURL: String = "", model: String = "") { self.id = id; self.name = name; self.baseURL = baseURL; self.model = model }
    public func endpoint(_ resource: String) throws -> URL {
        guard let u = URL(string: baseURL), u.scheme == "https", let host = u.host, !host.isEmpty,
              u.user == nil, u.password == nil, u.query == nil, u.fragment == nil else { throw CoreError.invalidEndpoint }
        return u.appendingPathComponent(resource)
    }
    /// What a consent to send text is given to: the address, and for 犀术AI also the terms that
    /// were shown, so that new terms are agreed to again.
    public var consentIdentity: String {
        guard let address = try? endpoint("chat/completions").absoluteString else { return "" }
        return id == BuiltInAI.providerID ? "\(address)#\(BuiltInAI.consentTerms)" : address
    }
    /// 犀术AI's service is asked in the messages format; every other provider in the chat format.
    public var wireFormat: AIWireFormat { id == BuiltInAI.providerID ? .messages : .chat }
}
/// The request formats a provider may speak. The consent identity stays the chat address
/// whatever the format, so a consent given once still holds.
public enum AIWireFormat: String, Codable {
    case chat, messages
    public var resource: String { self == .chat ? "chat/completions" : "messages" }
}
/// Each AI plugin is its own Buffer plugin with its own instruction; none runs until
/// the user explicitly taps Run.
public enum AIPrompt {
    public static let polish = "Polish the supplied text without changing its meaning or language. Return only the polished text."
    /// Quick Q&A: a short, everyday answer, like a friend replying in chat.
    public static let ask = """
    像朋友聊天一样，用口语在 2 到 4 句话里回答：先给结论，再补一句关键原因或例子。
    不用术语、标题、列表或 Markdown，不客套。
    不要提自己是 AI 或模型，也不说"无法联网""无法获取最新信息"之类的话；问到排名、价格、新闻等会变的内容时，直接按已知情况回答，最后轻提一句"可能已有变化"。
    用提问的语言回答。
    """
}
/// How much the model should think. Services spell this differently, so each level lists the
/// request fields to try in order; callers step to the next when a service rejects one (HTTP
/// 400/422) and remember what worked. The last entry is always "send nothing".
public enum AIThinking: String, CaseIterable, Codable {
    case off, minimal, low, medium, high, auto
    public var attempts: [[String: Any]] { attempts(model: "") }
    /// DeepSeek (V4 included) turns thinking off only with `thinking: {type: disabled}`, and its
    /// `reasoning_effort` knows only low/high/max, with thinking on at high by default; routers
    /// such as CometAPI pass `thinking` through. So DeepSeek models get DeepSeek's own spelling first.
    public func attempts(model: String) -> [[String: Any]] {
        let disabled: [String: Any] = ["thinking": ["type": "disabled"]]
        // 犀术AI's service takes the messages format's own switch and spells it for its model.
        if model == BuiltInAI.model {
            let budget: Int
            switch self {
            case .off: return [disabled, [:]]
            case .auto: return [[:]]
            case .minimal, .low: budget = 1024
            case .medium: budget = 4096
            case .high: budget = 16384
            }
            return [["thinking": ["type": "enabled", "budget_tokens": budget]], [:]]
        }
        if model.lowercased().contains("deepseek") {
            let enabled = ["type": "enabled"]
            switch self {
            case .off: return [disabled, ["reasoning_effort": "none"], [:]]
            case .minimal, .low: return [["thinking": enabled, "reasoning_effort": "low"], ["reasoning_effort": "low"], [:]]
            case .medium, .high: return [["thinking": enabled, "reasoning_effort": "high"], ["reasoning_effort": "high"], [:]]
            case .auto: return [[:]]
            }
        }
        switch self {
        case .off:
            // DeepSeek/GLM-style switch, Qwen-style switch, OpenAI-style effort, then nothing.
            return [disabled, ["enable_thinking": false], ["reasoning_effort": "none"], ["reasoning_effort": "minimal"], [:]]
        case .minimal: return [["reasoning_effort": "minimal"], ["reasoning_effort": "low"], [:]]
        case .low: return [["reasoning_effort": "low"], [:]]
        case .medium: return [["reasoning_effort": "medium"], [:]]
        case .high: return [["reasoning_effort": "high"], [:]]
        case .auto: return [[:]]
        }
    }
}
public enum AIRequest {
    /// `extra` adds request fields, such as one of `AIThinking.attempts`.
    public static func make(provider: ProviderConfiguration, key: String, source: String, instruction: String, consent: String,
                            extra: [String: Any] = [:]) throws -> URLRequest {
        guard !provider.model.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { throw CoreError.invalidEndpoint }
        let url = try provider.endpoint(provider.wireFormat.resource)
        guard consent == provider.consentIdentity else { throw CoreError.noConsent }
        guard source.utf8.count <= 64 * 1024 else { throw CoreError.tooLarge }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 45)
        request.httpMethod = "POST"
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.setValue("text/event-stream", forHTTPHeaderField: "Accept")
        request.setValue("Bearer \(key)", forHTTPHeaderField: "Authorization")
        var body: [String: Any] = ["model": provider.model, "stream": true, "messages": [["role": "system", "content": instruction], ["role": "user", "content": source]]]
        for (field, value) in extra where body[field] == nil { body[field] = value }
        if provider.wireFormat == .messages { body = AIMessagesFormat.body(fromChat: body) }
        request.httpBody = try JSONSerialization.data(withJSONObject: body)
        return request
    }
}
/// The messages format: a separate `system` field, and content as text or typed blocks.
public enum AIMessagesFormat {
    /// Turns a chat-format body into the messages format. System messages become `system`,
    /// picture parts become image blocks; fields that format has no place for are left out.
    public static func body(fromChat chat: [String: Any]) -> [String: Any] {
        var system = [String](), messages = [[String: Any]]()
        for message in chat["messages"] as? [[String: Any]] ?? [] {
            let role = message["role"] as? String ?? ""
            if role == "system" {
                if let text = message["content"] as? String, !text.isEmpty { system.append(text) }
            } else if role == "user" || role == "assistant" {
                messages.append(["role": role, "content": content(message["content"])])
            }
        }
        var body: [String: Any] = ["messages": messages]
        if !system.isEmpty { body["system"] = system.joined(separator: "\n\n") }
        for field in ["model", "stream", "max_tokens", "temperature", "top_p"] { if let value = chat[field] { body[field] = value } }
        if let stop = chat["stop"] as? String { body["stop_sequences"] = [stop] } else if let stop = chat["stop"] as? [String] { body["stop_sequences"] = stop }
        if let thinking = chat["thinking"] as? [String: Any], thinking["type"] is String { body["thinking"] = thinking }
        return body
    }
    private static func content(_ value: Any?) -> Any {
        guard let parts = value as? [[String: Any]] else { return value as? String ?? "" }
        return parts.compactMap { part -> [String: Any]? in
            switch part["type"] as? String {
            case "text": return ["type": "text", "text": part["text"] as? String ?? ""]
            case "image_url":
                guard let url = (part["image_url"] as? [String: Any])?["url"] as? String else { return nil }
                // data:<type>;base64,<data>
                if url.hasPrefix("data:"), let comma = url.firstIndex(of: ","), url[..<comma].hasSuffix(";base64") {
                    let type = url[url.index(url.startIndex, offsetBy: 5)..<comma].dropLast(";base64".count)
                    return ["type": "image", "source": ["type": "base64", "media_type": String(type), "data": String(url[url.index(after: comma)...])]]
                }
                return ["type": "image", "source": ["type": "url", "url": url]]
            default: return nil
            }
        }
    }
}
/// Reads a streamed answer, one decoder per format.
public protocol AIStreamDecoder {
    init()
    var text: String { get }
    var reasoning: String { get }
    var finished: Bool { get }
    mutating func append(_ data: Data) throws
    mutating func complete() throws -> String
}
extension SSETextDecoder: AIStreamDecoder {}
/// Reads a messages-format event stream: text and thinking deltas, then `message_delta` with
/// the stop reason and `message_stop`. An `error` event, a stop for any reason but the end of
/// the answer, or a stream that ends before `message_stop` is an incomplete answer. An `error`
/// event with a code is thrown as the `ServiceError` it names.
public struct MessagesTextDecoder: AIStreamDecoder {
    private var pending = Data()
    private var eventData = [String]()
    private var eventBytes = 0
    public private(set) var text = ""
    public private(set) var reasoning = ""
    private var content = ""
    public private(set) var finished = false
    private var successfulFinish = false
    public init() {}
    public mutating func append(_ data: Data) throws {
        guard pending.count + data.count <= 1024 * 1024, text.utf8.count <= 256 * 1024 else { throw CoreError.tooLarge }
        pending.append(data)
        while let i = pending.firstIndex(of: 10) {
            let bytes = pending[..<i]; pending.removeSubrange(...i)
            guard let s = String(data: bytes, encoding: .utf8) else { throw CoreError.incomplete }
            let line = s.hasSuffix("\r") ? String(s.dropLast()) : s
            if line.isEmpty { try event(); continue }
            if line.hasPrefix("data:") {
                let value = String(line.dropFirst(5)).trimmingCharacters(in: .whitespaces)
                eventBytes += value.utf8.count + 1
                guard eventBytes <= 1024 * 1024 else { throw CoreError.tooLarge }
                eventData.append(value)
            }
        }
    }
    private mutating func event() throws {
        guard !eventData.isEmpty else { return }
        let payload = eventData.joined(separator: "\n"); eventData.removeAll(); eventBytes = 0
        guard !finished, let data = payload.data(using: .utf8),
              let root = try JSONSerialization.jsonObject(with: data) as? [String: Any],
              let type = root["type"] as? String else { throw CoreError.incomplete }
        switch type {
        case "content_block_delta":
            let delta = root["delta"] as? [String: Any] ?? [:]
            switch delta["type"] as? String {
            case "text_delta": if let value = delta["text"] as? String { content += value; splitThinking() }
            case "thinking_delta":
                if let value = delta["thinking"] as? String, reasoning.utf8.count < 16 * 1024 { reasoning += value }
            default: break
            }
        case "message_delta":
            if let reason = (root["delta"] as? [String: Any])?["stop_reason"] as? String {
                guard reason == "end_turn" || reason == "stop_sequence" else { throw CoreError.incomplete }
                successfulFinish = true
            }
        case "message_stop":
            guard successfulFinish else { throw CoreError.incomplete }
            finished = true
        case "error": throw ServiceError(stopping: root) ?? CoreError.incomplete
        default: break // message_start, content_block_start/stop, ping
        }
        guard content.utf8.count <= 256 * 1024 else { throw CoreError.tooLarge }
    }
    /// Some models stream their thinking inline as `<think>…</think>` before the answer.
    private mutating func splitThinking() {
        let lead = content.drop { $0.isWhitespace }
        guard lead.hasPrefix("<think>") else { text = content; return }
        let inner = lead.dropFirst("<think>".count)
        if let close = inner.range(of: "</think>") {
            reasoning = String(String(inner[..<close.lowerBound]).prefix(8000))
            text = String(inner[close.upperBound...].drop { $0.isWhitespace })
        } else { reasoning = String(String(inner).prefix(8000)); text = "" }
    }
    public mutating func complete() throws -> String {
        if !pending.isEmpty { try append(Data("\n\n".utf8)) }
        try event()
        guard finished, successfulFinish, !text.isEmpty else { throw CoreError.incomplete }; return text
    }
}
public struct SSETextDecoder {
    private var pending = Data()
    private var eventData = [String]()
    private var eventBytes = 0
    /// Answer text, with any leading `<think>` block removed.
    public private(set) var text = ""
    /// Thinking so far (up to 16 KB), from `reasoning_content`/`reasoning` deltas or a `<think>` block; display only.
    public private(set) var reasoning = ""
    private var content = ""
    public private(set) var finished = false
    private var successfulFinish = false
    public init() {}
    public mutating func append(_ data: Data) throws {
        guard pending.count + data.count <= 1024 * 1024, text.utf8.count <= 256 * 1024 else { throw CoreError.tooLarge }
        pending.append(data)
        while let i = pending.firstIndex(of: 10) {
            let bytes = pending[..<i]; pending.removeSubrange(...i)
            guard let s = String(data: bytes, encoding: .utf8) else { throw CoreError.incomplete }
            let line = s.hasSuffix("\r") ? String(s.dropLast()) : s
            if line.isEmpty { try event(); continue }
            if line.hasPrefix("data:") {
                let value = String(line.dropFirst(5)).trimmingCharacters(in: .whitespaces)
                eventBytes += value.utf8.count + 1
                guard eventBytes <= 1024 * 1024 else { throw CoreError.tooLarge }
                eventData.append(value)
            }
        }
    }
    private mutating func event() throws {
        guard !eventData.isEmpty else { return }
        let payload = eventData.joined(separator: "\n"); eventData.removeAll(); eventBytes = 0
        if payload == "[DONE]" { guard successfulFinish else { throw CoreError.incomplete }; finished = true; return }
        guard !finished, let data = payload.data(using: .utf8),
              let root = try JSONSerialization.jsonObject(with: data) as? [String: Any] else { throw CoreError.incomplete }
        if let refusal = ServiceError(stopping: root) { throw refusal }
        guard root["error"] == nil, let choices = root["choices"] as? [[String: Any]] else { throw CoreError.incomplete }
        guard let first = choices.first else { return } // optional usage-only event
        if let reason = first["finish_reason"] as? String {
            guard reason == "stop" else { throw CoreError.incomplete }; successfulFinish = true
        }
        if let delta = first["delta"] as? [String: Any] {
            for key in ["reasoning_content", "reasoning"] { if let value = delta[key] as? String { noteReasoning(value) } }
            if let value = delta["content"] as? String { content += value; splitThinking() }
        }
        guard content.utf8.count <= 256 * 1024 else { throw CoreError.tooLarge }
    }
    private mutating func noteReasoning(_ value: String) {
        guard reasoning.utf8.count < 16 * 1024 else { return } // enough to show; never trimmed, so it only grows
        reasoning += value
    }
    /// Some models stream their thinking inline as `<think>…</think>` before the answer.
    private mutating func splitThinking() {
        let lead = content.drop { $0.isWhitespace }
        guard lead.hasPrefix("<think>") else { text = content; return }
        let inner = lead.dropFirst("<think>".count)
        if let close = inner.range(of: "</think>") {
            reasoning = String(String(inner[..<close.lowerBound]).prefix(8000))
            text = String(inner[close.upperBound...].drop { $0.isWhitespace })
        } else { reasoning = String(String(inner).prefix(8000)); text = "" }
    }
    public mutating func complete() throws -> String {
        if !pending.isEmpty { try append(Data("\n\n".utf8)) }
        try event()
        guard finished, successfulFinish, !text.isEmpty else { throw CoreError.incomplete }; return text
    }
}
/// Reject every redirect: credentials never follow redirects, including cross-origin ones.
public final class NoRedirectSessionDelegate: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
    public func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) { completionHandler(nil) }
}
public final class AIClient: @unchecked Sendable {
    private let makeConfiguration: @Sendable () -> URLSessionConfiguration
    public init(configuration: @escaping @Sendable () -> URLSessionConfiguration = { .ephemeral }) { makeConfiguration = configuration }
    /// `progress` receives the answer so far and the recent thinking.
    ///
    /// A request that is turned down throws `CoreError.response` with the status. With
    /// `explained` it throws what the service answered instead, a `ServiceError` whose code
    /// says why: 犀术AI's service has several reasons for one status. That holds for an answer
    /// the service stops half way too; without `explained` such an answer is `CoreError.incomplete`.
    public func generate(_ request: URLRequest, explained: Bool = false,
                         progress: @escaping @Sendable (_ text: String, _ reasoning: String) async -> Void) async throws -> String {
        // A request to the messages resource is answered in that format.
        request.url?.lastPathComponent == AIWireFormat.messages.resource
            ? try await generate(request, explained: explained, decoder: MessagesTextDecoder(), progress: progress)
            : try await generate(request, explained: explained, decoder: SSETextDecoder(), progress: progress)
    }
    /// The refusal in an answer, read no further than a refusal can reasonably be.
    private static func refusal(_ status: Int, _ bytes: URLSession.AsyncBytes) async throws -> ServiceError {
        var body = Data()
        do {
            for try await byte in bytes { body.append(byte); if body.count >= 16 * 1024 { break } }
        } catch { try Task.checkCancellation() } // cut off: the status alone still says something
        return ServiceError(status: status, body: body)
    }
    private func generate<Decoder: AIStreamDecoder>(_ request: URLRequest, explained: Bool, decoder start: Decoder,
                                                    progress: @escaping @Sendable (_ text: String, _ reasoning: String) async -> Void) async throws -> String {
        let config = makeConfiguration()
        config.urlCache = nil; config.httpCookieStorage = nil; config.httpShouldSetCookies = false
        config.timeoutIntervalForResource = 90
        let session = URLSession(configuration: config, delegate: NoRedirectSessionDelegate(), delegateQueue: nil)
        defer { session.invalidateAndCancel() }
        let (bytes, response) = try await session.bytes(for: request)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard (200..<300).contains(status) else {
            if explained { throw try await Self.refusal(status, bytes) }
            throw CoreError.response(status)
        }
        var decoder = start, packet = Data(), previous = "", previousReasoning = ""
        do {
            for try await byte in bytes {
                try Task.checkCancellation(); packet.append(byte)
                if byte == 10 || packet.count >= 4096 {
                    try decoder.append(packet); packet.removeAll(keepingCapacity: true)
                    if decoder.text != previous || decoder.reasoning != previousReasoning {
                        previous = decoder.text; previousReasoning = decoder.reasoning; await progress(previous, previousReasoning)
                    }
                    if decoder.finished { break }
                }
            }
            if !packet.isEmpty { try decoder.append(packet) }
            return try decoder.complete()
        } catch var refusal as ServiceError {
            guard explained else { throw CoreError.incomplete }
            refusal.isMidAnswer = !previous.isEmpty
            throw refusal
        }
    }
    public func models(provider: ProviderConfiguration, key: String) async throws -> [String] {
        let config = makeConfiguration(); config.urlCache = nil; config.httpCookieStorage = nil; config.httpShouldSetCookies = false
        config.timeoutIntervalForResource = 30
        let session = URLSession(configuration: config, delegate: NoRedirectSessionDelegate(), delegateQueue: nil)
        defer { session.invalidateAndCancel() }
        var req = URLRequest(url: try provider.endpoint("models"), timeoutInterval: 15)
        req.setValue("Bearer \(key)", forHTTPHeaderField: "Authorization")
        let (bytes, response) = try await session.bytes(for: req)
        guard let http = response as? HTTPURLResponse, (200..<300).contains(http.statusCode) else { throw CoreError.response((response as? HTTPURLResponse)?.statusCode ?? 0) }
        var data = Data()
        for try await byte in bytes {
            try Task.checkCancellation()
            guard data.count < 1024 * 1024 else { throw CoreError.tooLarge }
            data.append(byte)
        }
        let object = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        return (object?["data"] as? [[String: Any]] ?? []).compactMap { $0["id"] as? String }.sorted()
    }
}
