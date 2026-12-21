#if canImport(AuthenticationServices) && !os(watchOS)
// The watch never signs in itself: it borrows the phone's session (WatchAIHandoff).
import AuthenticationServices
import Foundation

/// Opens the service's sign-in page in the system's own sign-in sheet and waits for the page
/// to answer on this app's URL scheme. The page runs in the browser's process: the app sees
/// the address it comes back with and nothing typed into it.
@MainActor
public final class ServiceSignInBrowser: NSObject, ASWebAuthenticationPresentationContextProviding {
    private let anchor: @MainActor () -> ASPresentationAnchor
    private var session: ASWebAuthenticationSession?

    /// `anchor` returns the window the sheet belongs to.
    public init(anchor: @escaping @MainActor () -> ASPresentationAnchor) {
        self.anchor = anchor
    }

    public func open(_ page: URL, scheme: String) async throws -> URL {
        session?.cancel()
        defer { session = nil }
        return try await withCheckedThrowingContinuation { continuation in
            let session = ASWebAuthenticationSession(url: page, callbackURLScheme: scheme) { url, error in
                if let url {
                    continuation.resume(returning: url)
                } else if (error as? ASWebAuthenticationSessionError)?.code == .canceledLogin || error == nil {
                    continuation.resume(throwing: ServiceError.signInCancelled)
                } else {
                    continuation.resume(throwing: ServiceError(status: 0, code: "network", message: error?.localizedDescription ?? ""))
                }
            }
            session.presentationContextProvider = self
            // The browser's own cookies are used, so someone already signed in on the site
            // only has to agree.
            session.prefersEphemeralWebBrowserSession = false
            self.session = session
            // When it cannot start, the completion handler is not called.
            if !session.start() {
                continuation.resume(throwing: ServiceError(status: 0, code: "network", message: "The sign-in page could not be opened."))
            }
        }
    }

    public nonisolated func presentationAnchor(for session: ASWebAuthenticationSession) -> ASPresentationAnchor {
        MainActor.assumeIsolated { anchor() }
    }
}
#endif
