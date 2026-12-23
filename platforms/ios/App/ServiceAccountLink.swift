import RimesCore
import SwiftUI
import UIKit

/// Keeps the settings in line with the signed-in account while the app is open. 犀术AI joins the
/// provider list after signing in and leaves it after signing out, on whichever page that
/// happened, so the keyboard can use it without anything being set up.
struct ServiceAccountLink: ViewModifier {
    @EnvironmentObject private var settings: SettingsModel
    @EnvironmentObject private var account: ServiceAccountModel
    @Environment(\.scenePhase) private var phase

    /// What the settings follow. Compared as a whole, so one answer from the service saves once.
    private struct Known: Equatable {
        var loaded: Bool, signedIn: Bool, checked: Bool
        var ai: ServiceAIOffer?
        var model: ServiceAIModelNotice?
    }
    private var known: Known {
        Known(loaded: account.loaded, signedIn: account.phase == .signedIn, checked: account.aiChecked, ai: account.ai, model: account.aiModel)
    }

    func body(content: Content) -> some View {
        content
            .task { await come() }
            .onChange(of: phase) { _, now in if now == .active { Task { await come() } } }
            .onChange(of: known) { _, _ in sync() }
    }

    /// The app is in front. The settings and the session are both closed while the phone is
    /// locked, and the watch can start the app then: read what could not be read at launch.
    private func come() async {
        guard ServiceFeature.isEnabled(), UIApplication.shared.isProtectedDataAvailable else { return }
        settings.loadIfNeeded()
        if account.loaded { await account.refresh(ifOlderThan: 600) } else { await account.load() }
        sync()
    }

    private func sync() {
        guard settings.loaded, account.loaded else { return }
        var next = settings.value
        var changed = false
        var note = next.serviceNote
        note.signedIn = account.phase == .signedIn
        // Unknown while the service cannot be reached: what was known before stays.
        if account.aiChecked {
            changed = BuiltInAI.sync(offer: account.ai, name: L("犀术AI", "XSIME AI"), providers: &next.providers,
                                     selected: &next.selectedProvider, consents: &next.consents)
            note.model = account.aiModel
        }
        if note != next.serviceNote { next.serviceNote = note; changed = true }
        guard changed else { return }
        settings.value = next
        settings.save()
    }
}

extension AppConfiguration {
    /// The signed-in service's AI in the provider list, or nil while there is none.
    var builtInAI: ProviderConfiguration? { providers.first { $0.id == BuiltInAI.providerID } }
    /// The user has agreed to send submitted text to 犀术AI.
    var allowsBuiltInAI: Bool {
        get { builtInAI.map { consents.contains($0.consentIdentity) } ?? false }
        set {
            guard let identity = builtInAI?.consentIdentity else { return }
            consents.removeAll { $0 == identity }
            if newValue { consents.append(identity) }
        }
    }
    /// 犀术AI answers the keyboard, but the user has not been asked about sending text to it yet.
    var needsBuiltInAIConsent: Bool { builtInAI != nil && selectedProvider == BuiltInAI.providerID && !allowsBuiltInAI }
}

/// The way to an AI service for someone who has none: signing in is the short one, and an own
/// provider the other. Shown wherever AI is set up; shows nothing once a service is chosen.
struct AIServiceEntry<Row: View>: View {
    @EnvironmentObject private var settings: SettingsModel
    @EnvironmentObject private var account: ServiceAccountModel
    /// Dresses the row for the page it is on.
    @ViewBuilder let row: (_ title: String, _ detail: String, _ symbol: String) -> Row

    var body: some View {
        if settings.value.provider == nil {
            if ServiceFeature.isEnabled(), account.loaded, account.phase != .signedIn {
                NavigationLink { ServiceAccountView() } label: {
                    row(L("登录后使用犀术AI", "Sign in to use XSIME AI"), L("不用填 API Key", "No API key needed"), "person.crop.circle.badge.plus")
                }.accessibilityIdentifier("ai.entry.signIn")
            } else {
                NavigationLink { ProvidersView() } label: {
                    row(L("还没有 AI 服务", "No AI service yet"), L("先添加一个，AI 功能才能使用", "Add one to use the AI features"), "sparkles")
                }.accessibilityIdentifier("ai.entry.add")
            }
        }
    }
}
