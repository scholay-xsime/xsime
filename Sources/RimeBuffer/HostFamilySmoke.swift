import Cocoa

/// Checks what the three windows share: the same rail, the same switcher in
/// the title area, and that both take clicks where they are drawn. Nothing is
/// presented on screen and no host is really opened.
@MainActor
enum HostFamilySmoke {
    static func run(output: URL?) -> Bool {
        var failures: [String] = []
        func expect(_ condition: Bool, _ message: String) {
            if !condition { failures.append(message) }
        }
        if let output {
            try? FileManager.default.createDirectory(at: output, withIntermediateDirectories: true)
        }

        expect(HostDestination.allCases.map(\.title) == ["缓冲区", "胶囊", "信箱", "设置"], "host names")
        expect(HostNames.builtInExtensions == "内置扩展" && HostNames.official == "XSIME 官方",
               "plug-in names")
        expect(HostNames.title(for: .temporary) == "剪贴板", "clipboard page name")
        expect(PluginSource.builtIn.title == HostNames.official, "official producer")
        expect(MailboxModuleID.inbox.title == "收件", "inbox page name")

        // Settings: the real window, built but not shown.
        if let settings = SettingsWindowController.shared.hostFamilyWindowForSmoke() {
            check("settings", window: settings.window, switcher: settings.switcher,
                  rail: settings.rail, current: .settings, output: output, expect: expect)
            expect(settings.window.title.hasSuffix(HostNames.settings), "settings window title")
            let titles = settings.rail.entries.compactMap { entry -> String? in
                if case .item(let item) = entry { return item.title }
                return nil
            }
            expect(titles.contains(HostNames.buffer) && titles.contains(HostNames.mailbox)
                   && titles.contains(HostNames.capsule), "settings rail uses the host names")
            let captions = settings.rail.entries.compactMap { entry -> String? in
                if case .caption(let text) = entry { return text }
                return nil
            }
            expect(captions.allSatisfy { $0 == HostNames.builtInExtensions }, "settings rail caption")
            // All thirteen pages of a fresh profile show at the usual size, and the chosen one
            // stays in view at the smallest.
            expect(settings.rail.buttons.count >= 13 && settings.rail.showsEveryTile,
                   "settings rail shows every page at the usual size")
            if let last = titles.indices.last, case .item(let item) = settings.rail.entries.last ?? .caption("") {
                _ = last
                let usual = settings.window.frame
                settings.rail.onSelect?(item.id)
                settings.window.setFrame(NSRect(origin: usual.origin, size: settings.window.minSize), display: false)
                settings.window.layoutIfNeeded()
                expect(settings.rail.selectedID == item.id && settings.rail.showsSelection,
                       "settings rail keeps the chosen page in view at the smallest size")
                settings.window.setFrame(usual, display: false)
                settings.window.layoutIfNeeded()
            }
        } else {
            expect(false, "settings window")
        }

        // Mailbox: the real window on an empty, isolated store.
        if let mailbox = MailboxWindowController.shared.hostFamilyWindowForSmoke() {
            check("mailbox", window: mailbox.window, switcher: mailbox.switcher,
                  rail: mailbox.rail, current: .mailbox, output: output, expect: expect)
            expect(mailbox.window.title.hasSuffix(HostNames.mailbox), "mailbox window title")
        } else {
            expect(false, "mailbox window")
        }

        // Capsule: the manager's own pane on throw-away stores; its window has
        // no title bar, so the switcher sits in the pane's header.
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(
            "xsime-host-family-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let pane = CapsulePaneViewController(
            repository: CapsuleWindowRepository(
                contentStore: CapsuleContentStore(rootURL: root),
                passwordStore: CapsulePasswordStore(rootURL: root)),
            cloudSyncController: nil)
        let size = CapsuleWindowGeometry.defaultContentSize
        let capsuleWindow = NSWindow(contentRect: NSRect(origin: .zero, size: size),
                                     styleMask: [.titled, .fullSizeContentView],
                                     backing: .buffered, defer: false)
        capsuleWindow.titleVisibility = .hidden
        capsuleWindow.titlebarAppearsTransparent = true
        capsuleWindow.appearance = RimeUI.appKitAppearance
        CapsuleWindowGeometry.install(contentController: pane, in: capsuleWindow)
        capsuleWindow.setContentSize(size)
        pane.reloadFromStore()
        RunLoop.current.run(until: Date().addingTimeInterval(0.3))
        let parts = pane.hostFamilyPartsForSmoke
        if CapsuleNavigationPolicy.usesModules {
            check("capsule", window: capsuleWindow, switcher: parts.switcher, rail: parts.rail,
                  current: .capsule, output: output, expect: expect)
            expect(!parts.filters.isEmpty && parts.filters.filter(\.isChosen).count == 1,
                   "capsule filters show one choice")
            for chip in parts.filters {
                expect(takesClicks(chip, in: capsuleWindow), "capsule filter \(chip.title) takes clicks")
            }
            // Choosing a module on the rail changes the filters beside it.
            if let other = parts.rail.entries.compactMap({ entry -> HostRailItem? in
                if case .item(let item) = entry, item.id != parts.rail.selectedID { return item }
                return nil
            }).first {
                parts.rail.buttons[other.id]?.performClick(nil)
                expect(pane.hostFamilyPartsForSmoke.rail.selectedID == other.id, "capsule rail selects a module")
            }
        }

        for failure in failures { print("FAIL host-family: \(failure)") }
        if failures.isEmpty { print("host-family-smoke passed") }
        return failures.isEmpty
    }

    private static func check(_ name: String, window: NSWindow, switcher: HostSwitcherView,
                              rail: HostRailView, current: HostDestination, output: URL?,
                              expect: (Bool, String) -> Void) {
        window.layoutIfNeeded()
        window.contentView?.layoutSubtreeIfNeeded()
        window.displayIfNeeded()
        expect(switcher.current == current, "\(name): current host")
        expect(switcher.destinationTitles == HostDestination.allCases.map(\.title),
               "\(name): four hosts in order")
        expect(!switcher.isHiddenOrHasHiddenAncestor && switcher.window === window,
               "\(name): switcher is in the window")
        expect(abs(rail.frame.width - HostRailMetrics.width) < 0.5, "\(name): rail width \(rail.frame.width)")
        expect(rail.selectedID != nil && rail.buttons.values.filter(\.isChosen).count == 1,
               "\(name): rail shows one choice")
        for button in rail.buttons.values {
            expect(abs(button.frame.width - HostRailMetrics.itemWidth) < 0.5
                   && abs(button.frame.height - rail.density.itemHeight) < 0.5,
                   "\(name): rail tile size \(button.frame.size)")
        }
        if let chosen = rail.buttons.values.first(where: \.isChosen) {
            expect(takesClicks(chosen, in: window), "\(name): chosen rail tile takes clicks")
        }

        // Every name takes clicks where it is drawn, and asks for its own host.
        var opened: [HostDestination] = []
        let open = switcher.open
        switcher.open = { opened.append($0) }
        defer { switcher.open = open }
        let buttons = switcher.subviews.flatMap(\.subviews).compactMap { $0 as? NSButton }
        expect(buttons.count == HostDestination.allCases.count, "\(name): switcher buttons")
        for button in buttons {
            expect(takesClicks(button, in: window), "\(name): \(button.title) takes clicks")
            button.performClick(nil)
        }
        expect(opened == HostDestination.allCases.filter { $0 != current },
               "\(name): names open the other three hosts, got \(opened.map(\.rawValue))")
        let trailing = switcher.convert(switcher.bounds, to: nil).maxX
        expect(trailing <= window.frame.width, "\(name): switcher fits the window")

        guard let output, let frame = window.contentView?.superview else { return }
        frame.layoutSubtreeIfNeeded()
        frame.displayIfNeeded()
        guard let bitmap = frame.bitmapImageRepForCachingDisplay(in: frame.bounds) else {
            expect(false, "\(name): bitmap")
            return
        }
        frame.cacheDisplay(in: frame.bounds, to: bitmap)
        let wrote = (try? bitmap.representation(using: .png, properties: [:])?
            .write(to: output.appendingPathComponent("\(name)-window.png"), options: .atomic)) != nil
        expect(wrote, "\(name): window picture")
    }

    private static func takesClicks(_ view: NSView, in window: NSWindow) -> Bool {
        guard let frame = window.contentView?.superview else { return false }
        let center = view.convert(NSPoint(x: view.bounds.midX, y: view.bounds.midY), to: nil)
        let point = frame.superview.map { frame.convert(center, to: $0) } ?? center
        guard let hit = frame.hitTest(point) else { return false }
        return hit === view || hit.isDescendant(of: view)
    }
}
