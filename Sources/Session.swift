import Foundation

// Store the original values before changing them. A separate process can use
// the same record if the menu app is force-quit or macOS ends its session.
private struct Recovery: Codable {
    let id: UUID
    var restoreSleep: Bool
    var brightness: Float?
    var mutedOutput: AudioOutput?

    static let directory = URL.applicationSupportDirectory.appending(path: "LidAwake")
    static let file = directory.appending(path: "session.json")

    func save() throws {
        try FileManager.default.createDirectory(at: Self.directory, withIntermediateDirectories: true)
        try JSONEncoder().encode(self).write(to: Self.file, options: .atomic)
    }

    static func restore(expectedID: UUID? = nil) throws {
        guard FileManager.default.fileExists(atPath: file.path) else { return }
        let state = try JSONDecoder().decode(Self.self, from: Data(contentsOf: file))
        guard expectedID == nil || state.id == expectedID else { return }
        var restorationError: Error?
        if let brightness = state.brightness {
            do { try BuiltInPanel.set(brightness) } catch { restorationError = error }
        }
        if let output = state.mutedOutput {
            do { try output.setMuted(false) } catch { restorationError = error }
        }
        if state.restoreSleep { try MacPower.setSleepDisabled(false) }
        if let restorationError { throw restorationError }
        try FileManager.default.removeItem(at: file)
    }
}

final class Session {
    private var record: Recovery?
    private var guardProcess: Process?
    private let displayHold = DisplayHold()
    private var heartbeat: Pipe?
    private var nextBrightnessCheck = Date.distantPast
    private var managedOutput: AudioOutput?
    private var nextAudioCheck = Date.distantPast
    var enabled: Bool { record != nil }
    var dimmed: Bool { record?.brightness != nil }

    // The child sleeps on a pipe. EOF without a clean stop means the app died.
    static func runGuard(id: UUID) {
        _ = FileHandle.standardInput.readDataToEndOfFile()
        for _ in 0..<4 {
            do {
                try Recovery.restore(expectedID: id)
                return
            } catch { Thread.sleep(forTimeInterval: 1) }
        }
    }

    private func startGuard(id: UUID) throws {
        let child = Process()
        let pipe = Pipe()
        child.executableURL = Bundle.main.executableURL
        child.arguments = ["--guard", id.uuidString]
        child.standardInput = pipe
        try child.run()
        heartbeat = pipe
        guardProcess = child
    }

    static func recoverIfNeeded() throws {
        try Recovery.restore()
    }

    func start() throws {
        guard !enabled else { return }
        try Recovery.restore()
        guard let original = MacPower.sleepDisabled, MacPower.closed != nil else {
            throw PowerError("暂时无法读取系统休眠或合盖状态。")
        }
        let state = Recovery(id: UUID(), restoreSleep: !original)
        try startGuard(id: state.id)
        record = state
        do {
            try state.save()
            try MacPower.setSleepDisabled(true)
        } catch {
            try stop()
            throw error
        }
    }

    func update(closed: Bool?, keepDisplay: Bool = false) throws {
        guard var state = record else { return }
        if guardProcess?.isRunning != true { try startGuard(id: state.id) }
        guard let closed else { throw PowerError("正在等待合盖状态。") }
        if MacPower.sleepDisabled != true {
            // Only take ownership when we actually have to change the flag.
            if !state.restoreSleep {
                state.restoreSleep = true
                try state.save()
                record = state
            }
            try MacPower.setSleepDisabled(true)
        }
        if closed {
            try displayHold.acquire()
            guard state.brightness == nil || Date() >= nextBrightnessCheck else { return }
            let current = try BuiltInPanel.read()
            if state.brightness == nil {
                state.brightness = current
                try state.save()
                record = state
            }
            if current > 0 { try BuiltInPanel.set(0) }
            nextBrightnessCheck = Date().addingTimeInterval(2)
        } else {
            if keepDisplay {
                try displayHold.acquire()
            } else {
                displayHold.release()
            }
            if let brightness = state.brightness {
                try BuiltInPanel.set(brightness)
                state.brightness = nil
                try state.save()
                record = state
            }
        }
    }

    func syncMute(_ enabled: Bool) throws {
        guard var state = record else { return }
        if enabled, managedOutput != nil, Date() < nextAudioCheck { return }
        let current = enabled ? try AudioOutput.current() : nil
        nextAudioCheck = Date().addingTimeInterval(2)
        guard current != managedOutput || (!enabled && state.mutedOutput != nil) else { return }
        if let previous = state.mutedOutput {
            try previous.setMuted(false)
            state.mutedOutput = nil
            try state.save()
            record = state
        }
        managedOutput = nil
        if let current, try !current.isMuted() {
            state.mutedOutput = current
            try state.save()
            record = state
            try current.setMuted(true)
        }
        managedOutput = current
    }

    func stop() throws {
        guard let record else { return }
        try Recovery.restore(expectedID: record.id)
        displayHold.release()
        self.record = nil
        managedOutput = nil
        heartbeat?.fileHandleForWriting.closeFile()
        heartbeat = nil
        guardProcess = nil
    }
}
