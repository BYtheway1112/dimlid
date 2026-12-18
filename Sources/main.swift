import AppKit
import ServiceManagement
import IOKit.ps

if CommandLine.arguments.dropFirst() == ["--mcp-server"] {
    MCPServer.run()
    exit(0)
}

if CommandLine.arguments.count == 3, CommandLine.arguments[1] == "--guard",
   let id = UUID(uuidString: CommandLine.arguments[2]) {
    Session.runGuard(id: id)
    exit(0)
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    private let session = Session()
    private let menu = NSMenu()
    private let status = NSMenuItem()
    private let toggle = NSMenuItem()
    private let battery = NSMenuItem()
    private let mute = NSMenuItem()
    private let duration = NSMenuItem()
    private let durations = NSMenu()
    private let timedDisplay = NSMenuItem()
    private let control = LocalControl()
    private var plan = AwakePlan()
    private var pluggedIn = MacPower.pluggedIn ?? false
    private var sourceEvents: CFRunLoopSource?
    private var nextSourceCheck = Date.distantPast
    private var sleepFallback: Date?
    private var quitting = false
    private var recoveryPending = true
    private let sleepDisplay = NSMenuItem()
    private let login = NSMenuItem()
    private var item: NSStatusItem!
    private var signals: [DispatchSourceSignal] = []
    private var timer: Timer?
    private var failure: String?
    private var nextRetry = Date.distantPast

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.accessory)
        item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        menu.delegate = self
        menu.autoenablesItems = false
        menu.minimumWidth = 220
        add(toggle, "开启防休眠", #selector(togglePower))
        toggle.onStateImage = indicator(.systemGreen)
        toggle.mixedStateImage = indicator(.systemOrange)
        status.isEnabled = false
        menu.addItem(status)
        menu.addItem(.separator())
        duration.title = "定时结束"
        duration.submenu = durations
        menu.addItem(duration)
        add(battery, "使用电池时保持唤醒", #selector(toggleBattery))
        add(mute, "保活时自动静音", #selector(toggleMute))
        menu.addItem(.separator())
        add(sleepDisplay, "立即熄屏", #selector(turnOffDisplay))
        add(NSMenuItem(), "立即睡眠", #selector(sleepNow))
        menu.addItem(.separator())
        add(login, "登录时打开", #selector(toggleLogin))
        menu.addItem(.separator())
        let quit = menu.addItem(withTitle: "退出", action: #selector(quitApp), keyEquivalent: "q")
        quit.target = self
        buildDurations()
        item.menu = menu

        for number in [SIGTERM, SIGINT] {
            signal(number, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
            source.setEventHandler { NSApp.terminate(nil) }
            source.resume()
            signals.append(source)
        }
        let poll = Timer(timeInterval: 0.5, repeats: true) { [weak self] _ in self?.refresh() }
        RunLoop.main.add(poll, forMode: .common)
        timer = poll
        let workspace = NSWorkspace.shared.notificationCenter
        workspace.addObserver(self, selector: #selector(willSleep), name: NSWorkspace.willSleepNotification, object: nil)
        workspace.addObserver(self, selector: #selector(didWake), name: NSWorkspace.didWakeNotification, object: nil)
        sourceEvents = IOPSNotificationCreateRunLoopSource({ context in
            guard let context else { return }
            let delegate = Unmanaged<AppDelegate>.fromOpaque(context).takeUnretainedValue()
            delegate.powerChanged()
        }, Unmanaged.passUnretained(self).toOpaque())?.takeRetainedValue()
        if let sourceEvents { CFRunLoopAddSource(CFRunLoopGetMain(), sourceEvents, .commonModes) }
        refresh()
        control.start { [weak self] request in
            guard let self else { throw PowerError("DimLid 已退出。") }
            return try self.handleControl(request)
        }
    }

    private func add(_ row: NSMenuItem, _ title: String, _ action: Selector) {
        row.title = title
        row.action = action
        row.target = self
        menu.addItem(row)
    }

    private func indicator(_ color: NSColor) -> NSImage {
        NSImage(size: NSSize(width: 12, height: 12), flipped: false) { rect in
            color.setFill()
            NSBezierPath(ovalIn: rect.insetBy(dx: 2.5, dy: 2.5)).fill()
            return true
        }
    }

    // Keep the eclipse readable as a single-color macOS menu bar template.
    private func menuIcon(active: Bool) -> NSImage {
        let mark = NSImage(size: NSSize(width: 18, height: 18), flipped: false) { _ in
            let shape = NSBezierPath(ovalIn: NSRect(x: 1, y: 1, width: 16, height: 16))
            let cutout = active ? NSRect(x: 5.4, y: 2.4, width: 10.2, height: 10.2)
                                : NSRect(x: 2.5, y: 2.5, width: 13, height: 13)
            shape.appendOval(in: cutout)
            shape.windingRule = .evenOdd
            NSColor.black.setFill()
            shape.fill()
            return true
        }
        mark.isTemplate = true
        return mark
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        guard NSApp.modalWindow == nil else { return true }
        NSApp.activate(ignoringOtherApps: true)
        menu.popUp(positioning: nil, at: NSEvent.mouseLocation, in: nil)
        return true
    }

    func menuWillOpen(_ menu: NSMenu) {
        login.state = SMAppService.mainApp.status == .enabled ? .on : .off
        powerChanged()
    }

    private func powerChanged() {
        nextSourceCheck = .distantPast
        nextRetry = .distantPast
        refresh()
    }

    private func applyChanges() {
        plan.save()
        nextRetry = .distantPast
        refresh()
    }

    private func refresh() {
        let now = Date()
        if now >= nextSourceCheck {
            if let value = MacPower.pluggedIn { pluggedIn = value }
            nextSourceCheck = now.addingTimeInterval(5)
        }
        if plan.expire(at: now) {
            plan.save()
            nextRetry = .distantPast
        }
        if let sleepFallback, now >= sleepFallback {
            self.sleepFallback = nil
            plan.sleeping = false
        }
        let shouldRun = !quitting && plan.shouldRun(pluggedIn: pluggedIn)
        if now >= nextRetry {
            do {
                if recoveryPending {
                    try Session.recoverIfNeeded()
                    recoveryPending = false
                }
                if shouldRun {
                    try session.start()
                    try session.update(closed: MacPower.closed,
                                       keepDisplay: plan.deadline != nil && plan.keepDisplay)
                    try session.syncMute(plan.mute)
                } else {
                    try session.stop()
                }
                failure = nil
            } catch {
                failure = error.localizedDescription
                // A missing permission needs user action. Avoid spawning a guard
                // and running sudo every three seconds until the menu is reopened.
                nextRetry = session.enabled || recoveryPending ? now.addingTimeInterval(3) : .distantFuture
            }
        }
        plan.track(active: session.enabled && shouldRun, now: now)
        updateMenu()
    }

    private func updateMenu() {
        let message: String
        if let failure {
            message = failure
        } else if plan.sleeping {
            message = "等待 Mac 唤醒"
        } else if session.enabled {
            message = session.dimmed ? "已合盖 · 内屏亮度为零" : "已开启 · 合盖自动黑屏"
        } else if plan.requested {
            message = "已暂停 · 接电后自动恢复"
        } else {
            message = "已关闭 · 跟随系统休眠"
        }
        let power = pluggedIn ? "已接入电源" : "正在使用电池"
        let hint = "息幕 · " + message + "\n" + power
        if item.button?.toolTip != hint { item.button?.toolTip = hint }
        let action = plan.requested ? "关闭防休眠" : "开启防休眠"
        if toggle.title != action { toggle.title = action }
        if failure != nil || plan.sleeping || (plan.requested && !session.enabled) {
            toggle.state = .mixed
        } else {
            toggle.state = session.enabled ? .on : .off
        }
        mute.state = plan.mute ? .on : .off
        battery.state = plan.batteryAllowed ? .on : .off
        battery.title = plan.temporaryBattery ? "使用电池时保持唤醒（本次）" : "使用电池时保持唤醒"
        timedDisplay.state = plan.keepDisplay ? .on : .off
        sleepDisplay.isEnabled = session.enabled && !session.dimmed && !plan.sleeping
        let timerTitle = plan.minutes.map { "定时结束 · " + AwakePlan.duration($0) } ?? "定时结束"
        if duration.title != timerTitle { duration.title = timerTitle }
        for row in durations.items where !row.isSeparatorItem && row.tag >= 0 {
            row.state = row.tag == (plan.minutes ?? 0) ? .on : .off
        }
        guard status.title != message else { return }
        status.title = message
        status.attributedTitle = NSAttributedString(string: message, attributes: [
            .font: NSFont.systemFont(ofSize: 11),
            .foregroundColor: NSColor.secondaryLabelColor
        ])
        status.toolTip = failure
        item.button?.image = failure == nil ? menuIcon(active: session.enabled)
            : NSImage(systemSymbolName: "exclamationmark.triangle.fill", accessibilityDescription: failure)
        item.button?.setAccessibilityLabel("息幕 · " + message)
    }

    private func buildDurations() {
        durations.removeAllItems()
        let indefinite = durations.addItem(withTitle: "不限时", action: #selector(setTimer(_:)), keyEquivalent: "")
        indefinite.target = self
        indefinite.tag = 0
        durations.addItem(.separator())
        var choices = [30, 60, 120, 180, 360, 720]
        if let minutes = plan.minutes, !choices.contains(minutes) { choices.append(minutes) }
        for minutes in choices.sorted() {
            let row = durations.addItem(withTitle: AwakePlan.duration(minutes), action: #selector(setTimer(_:)), keyEquivalent: "")
            row.tag = minutes
            row.target = self
        }
        durations.addItem(.separator())
        let custom = durations.addItem(withTitle: "自定义时长…", action: #selector(customTimer), keyEquivalent: "")
        custom.target = self
        custom.tag = -1
        durations.addItem(.separator())
        timedDisplay.title = "定时期间防止自动熄屏"
        timedDisplay.target = self
        timedDisplay.action = #selector(toggleTimedDisplay)
        timedDisplay.tag = -2
        durations.addItem(timedDisplay)
    }

    @objc private func toggleTimedDisplay() {
        plan.keepDisplay.toggle()
        applyChanges()
    }

    @objc private func setTimer(_ sender: NSMenuItem) {
        if sender.tag == 0 || sender.tag == plan.minutes {
            plan.setRequested(true)
        } else {
            plan.schedule(minutes: sender.tag, now: Date())
        }
        applyChanges()
    }

    @objc private func customTimer() {
        let alert = NSAlert()
        alert.messageText = "自定义保活时长"
        alert.informativeText = "到时自动结束保活。可设 1 分钟至 7 天。"
        let hours = NSTextField(string: "0")
        let minutes = NSTextField(string: "30")
        for field in [hours, minutes] {
            field.alignment = .center
            field.widthAnchor.constraint(equalToConstant: 62).isActive = true
        }
        let stack = NSStackView(views: [hours, NSTextField(labelWithString: "小时"),
                                       minutes, NSTextField(labelWithString: "分钟")])
        stack.frame = NSRect(x: 0, y: 0, width: 225, height: 28)
        stack.spacing = 8
        alert.accessoryView = stack
        alert.addButton(withTitle: "开始计时")
        alert.addButton(withTitle: "取消")
        alert.window.initialFirstResponder = hours
        NSApp.activate(ignoringOtherApps: true)
        while alert.runModal() == .alertFirstButtonReturn {
            guard let h = Int(hours.stringValue), let m = Int(minutes.stringValue),
                  (0...168).contains(h), (0...59).contains(m), (1...10080).contains(h * 60 + m) else {
                alert.informativeText = "小时和分钟请填整数，分钟为 0–59，总时长为 1 分钟至 7 天。"
                continue
            }
            plan.schedule(minutes: h * 60 + m, now: Date())
            buildDurations()
            applyChanges()
            break
        }
    }

    private func confirmIfClosed() -> Bool {
        guard session.enabled, MacPower.closed == true else { return true }
        let alert = NSAlert()
        alert.messageText = "现在停止防休眠？"
        alert.informativeText = "电脑已合盖，恢复休眠后远程连接可能中断。"
        alert.addButton(withTitle: "继续保持唤醒")
        alert.addButton(withTitle: "停止防休眠")
        NSApp.activate(ignoringOtherApps: true)
        return alert.runModal() == .alertSecondButtonReturn
    }

    @objc private func togglePower() {
        if plan.requested && !confirmIfClosed() { return }
        plan.setRequested(!plan.requested)
        applyChanges()
    }

    @objc private func toggleBattery() {
        if plan.batteryAllowed && !pluggedIn && !confirmIfClosed() { return }
        plan.allowBattery = !plan.batteryAllowed
        plan.temporaryBattery = false
        applyChanges()
    }

    @objc private func toggleMute() {
        plan.mute.toggle()
        applyChanges()
    }

    @objc private func willSleep() {
        plan.sleeping = true
        sleepFallback = Date().addingTimeInterval(15)
        nextRetry = .distantPast
        refresh()
    }

    @objc private func didWake() {
        sleepFallback = nil
        plan.sleeping = false
        powerChanged()
    }

    @objc private func sleepNow() {
        guard !plan.sleeping, confirmIfClosed() else { return }
        willSleep()
        do {
            if let failure { throw PowerError(failure) }
            try MacPower.sleepNow()
        } catch {
            didWake()
            NSAlert(error: error).runModal()
        }
    }

    @objc private func turnOffDisplay() {
        guard session.enabled, MacPower.closed == false, MacPower.sleepDisabled == true else { return }
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/pmset")
        process.arguments = ["displaysleepnow"]
        do {
            try process.run()
            process.waitUntilExit()
            if process.terminationStatus != 0 { throw PowerError("系统未能关闭显示器。") }
        } catch { NSAlert(error: error).runModal() }
    }

    private func handleControl(_ request: ControlRequest) throws -> [String: Any] {
        guard !quitting else { throw PowerError("DimLid 正在退出。") }
        if request.name != "dimlid_status" && (plan.sleeping || NSApp.modalWindow != nil) {
            throw PowerError("等待唤醒或窗口中的操作完成后重试。")
        }
        switch request.name {
        case "dimlid_start":
            if let minutes = request.minutes {
                plan.schedule(minutes: minutes, now: Date())
            } else {
                plan.setRequested(true)
            }
            plan.temporaryBattery = request.allowBattery && !plan.allowBattery
            buildDurations()
            applyChanges()
        case "dimlid_stop":
            if MacPower.closed != false && !request.confirmClosed {
                throw PowerError("合盖时结束保活会中断远程连接。请先确认，或开盖后操作。")
            }
            plan.setRequested(false)
            applyChanges()
        case "dimlid_status": powerChanged()
        default: throw PowerError("未知操作。")
        }
        let now = Date()
        var result: [String: Any] = [
            "running": true, "requested": plan.requested,
            "active": session.enabled && MacPower.sleepDisabled == true && plan.shouldRun(pluggedIn: pluggedIn),
            "system_sleep_disabled": MacPower.sleepDisabled as Any,
            "lid_closed": MacPower.closed as Any, "plugged_in": pluggedIn,
            "battery_allowed": plan.batteryAllowed, "battery_this_run": plan.temporaryBattery,
            "auto_mute": plan.mute, "timed_display_awake": plan.keepDisplay,
            "elapsed_seconds": Int(plan.elapsed(at: now)), "status": status.title
        ]
        if let deadline = plan.deadline {
            result["remaining_seconds"] = Int(ceil(max(0, deadline.timeIntervalSince(now))))
            result["ends_at"] = ISO8601DateFormatter().string(from: deadline)
        }
        if let value = try? BuiltInPanel.read() { result["brightness"] = value }
        if let failure { result["warning"] = failure }
        return result
    }

    @objc private func toggleLogin() {
        let service = SMAppService.mainApp
        do {
            switch service.status {
            case .enabled: try service.unregister()
            case .requiresApproval: SMAppService.openSystemSettingsLoginItems()
            default:
                try service.register()
                if service.status == .requiresApproval { SMAppService.openSystemSettingsLoginItems() }
            }
        } catch { NSAlert(error: error).runModal() }
    }

    @objc private func quitApp() {
        if confirmIfClosed() { NSApp.terminate(nil) }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        quitting = true
        nextRetry = .distantPast
        refresh()
        if session.enabled {
            let alert = NSAlert()
            alert.messageText = "暂时无法恢复原设置"
            alert.informativeText = failure ?? "应用将继续重试。"
            alert.runModal()
            quitting = false
            return .terminateCancel
        }
        return .terminateNow
    }
}

// A second launch must never take ownership of the first instance's recovery record.
let lockFile = URL.applicationSupportDirectory.appending(path: "LidAwake")
try FileManager.default.createDirectory(at: lockFile, withIntermediateDirectories: true)
let lock = open(lockFile.appending(path: "app.lock").path, O_CREAT | O_RDWR | O_CLOEXEC, 0o600)
guard lock >= 0, flock(lock, LOCK_EX | LOCK_NB) == 0 else { exit(1) }
let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.run()
