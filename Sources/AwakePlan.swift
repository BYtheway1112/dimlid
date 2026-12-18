import Foundation

// A power pause suspends active time, but never extends a user's deadline.
struct AwakePlan {
    private(set) var requested: Bool
    private(set) var deadline: Date?
    private(set) var minutes: Int?
    var allowBattery: Bool
    var temporaryBattery = false
    var batteryAllowed: Bool { allowBattery || temporaryBattery }
    var keepDisplay: Bool
    var mute: Bool
    var sleeping = false
    private var startedAt: Date?
    private var accumulated: TimeInterval = 0

    init(defaults: UserDefaults = .standard) {
        requested = defaults.bool(forKey: "requested")
        allowBattery = defaults.bool(forKey: "allowBattery")
        keepDisplay = defaults.bool(forKey: "keepDisplay")
        mute = defaults.bool(forKey: "mute")
        if requested, let date = defaults.object(forKey: "deadline") as? Date {
            deadline = date
            minutes = defaults.integer(forKey: "minutes")
        }
    }

    func save(to defaults: UserDefaults = .standard) {
        defaults.set(requested, forKey: "requested")
        defaults.set(allowBattery, forKey: "allowBattery")
        defaults.set(keepDisplay, forKey: "keepDisplay")
        defaults.set(mute, forKey: "mute")
        defaults.set(deadline, forKey: "deadline")
        defaults.set(minutes, forKey: "minutes")
    }

    mutating func setRequested(_ value: Bool) {
        requested = value
        deadline = nil
        minutes = nil
        if !value {
            temporaryBattery = false
            accumulated = 0
            startedAt = nil
        }
    }

    mutating func schedule(minutes duration: Int, now: Date) {
        requested = true
        deadline = now.addingTimeInterval(TimeInterval(duration * 60))
        minutes = duration
    }

    mutating func expire(at now: Date) -> Bool {
        guard let deadline, deadline <= now else { return false }
        setRequested(false)
        return true
    }

    func shouldRun(pluggedIn: Bool) -> Bool {
        requested && !sleeping && (pluggedIn || batteryAllowed)
    }

    mutating func track(active: Bool, now: Date) {
        if active && startedAt == nil {
            startedAt = now
        } else if !active, let startedAt {
            accumulated += max(0, now.timeIntervalSince(startedAt))
            self.startedAt = nil
        }
    }

    func elapsed(at now: Date) -> TimeInterval {
        accumulated + max(0, now.timeIntervalSince(startedAt ?? now))
    }

    static func duration(_ minutes: Int) -> String {
        var parts: [String] = []
        if minutes >= 60 { parts.append("\(minutes / 60) 小时") }
        if minutes % 60 != 0 { parts.append("\(minutes % 60) 分钟") }
        return parts.joined(separator: " ")
    }
}
