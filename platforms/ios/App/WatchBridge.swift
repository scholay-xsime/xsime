import Foundation
import RimesCore
import UIKit
import WatchConnectivity

/// The iPhone's side of WatchAIHandoff. When the watch app asks, hand over the 犀术AI address
/// and a current access token, but only if the user already agreed to send text to 犀术AI on
/// this phone. The refresh token stays in this phone's keychain.
final class WatchBridge: NSObject, WCSessionDelegate {
    static let shared = WatchBridge()

    /// Started at launch, including a background launch the watch's message caused.
    func start() {
        guard WCSession.isSupported() else { return }
        WCSession.default.delegate = self
        WCSession.default.activate()
    }

    func session(_ session: WCSession, didReceiveMessage message: [String: Any],
                 replyHandler: @escaping ([String: Any]) -> Void) {
        guard WatchAIHandoff.isRequest(message) else { replyHandler(WatchAIHandoff.reply(.failed)); return }
        Task { @MainActor in
            // A background launch has a few seconds; ask for a little more while the token is fetched.
            let background = UIApplication.shared.beginBackgroundTask(withName: "WatchAIHandoff")
            let answer = await Self.answer(protectedData: UIApplication.shared.isProtectedDataAvailable)
            replyHandler(answer)
            if background != .invalid { UIApplication.shared.endBackgroundTask(background) }
        }
    }

    static func answer(protectedData: Bool) async -> [String: Any] {
        // Settings and tokens are only readable while the phone is unlocked.
        guard protectedData else { return WatchAIHandoff.reply(.locked) }
        let configuration = ConfigurationStore().load()
        switch WatchAIHandoff.decide(providers: configuration.providers, consents: configuration.consents,
                                     serviceEnabled: ServiceFeature.isEnabled()) {
        case .failure(let refusal):
            return WatchAIHandoff.reply(refusal)
        case .success(let provider):
            do {
                let token = try await ServiceAccount.sharedOnDevice().accessToken()
                return WatchAIHandoff.reply(.init(baseURL: provider.baseURL, token: token.token, expiresAt: token.expiresAt,
                                                  model: configuration.serviceNote.shownModel))
            } catch let error as ServiceError where error.endsSession {
                return WatchAIHandoff.reply(.signedOut)
            } catch {
                return WatchAIHandoff.reply(.failed)
            }
        }
    }

    func session(_ session: WCSession, activationDidCompleteWith state: WCSessionActivationState, error: Error?) {}
    func sessionDidBecomeInactive(_ session: WCSession) {}
    /// After the user switches watches, start again for the new one.
    func sessionDidDeactivate(_ session: WCSession) { session.activate() }
}
