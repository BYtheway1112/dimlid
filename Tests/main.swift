import Foundation

// Standalone checks, with no connection to the menu app and no pmset writes.
let suite = "test.dimlid." + UUID().uuidString
let defaults = UserDefaults(suiteName: suite)!
defer { defaults.removePersistentDomain(forName: suite) }
var plan = AwakePlan(defaults: defaults)
let now = Date(timeIntervalSince1970: 1000)
precondition(!plan.requested && !plan.shouldRun(pluggedIn: true))
plan.setRequested(true)
precondition(plan.shouldRun(pluggedIn: true) && !plan.shouldRun(pluggedIn: false))
plan.sleeping = true
precondition(!plan.shouldRun(pluggedIn: true))
plan.sleeping = false
plan.schedule(minutes: 30, now: now)
plan.temporaryBattery = true
precondition(plan.shouldRun(pluggedIn: false))
plan.save(to: defaults)
let restored = AwakePlan(defaults: defaults)
precondition(restored.requested && !restored.batteryAllowed && restored.deadline == now.addingTimeInterval(1800))
precondition(!plan.expire(at: now.addingTimeInterval(1799)))
precondition(plan.expire(at: now.addingTimeInterval(1800)))
precondition(!plan.requested && !plan.batteryAllowed && plan.deadline == nil)

func request(_ name: String, _ args: JSONObject) -> ControlRequest? {
    try? ControlRequest(["name": name, "arguments": args])
}
for value: Any in [true, "1", 0, -1, 1.5, 10081] {
    precondition(request("dimlid_start", ["minutes": value]) == nil)
}
precondition(request("dimlid_start", ["minutes": 1])?.minutes == 1)
precondition(request("dimlid_start", ["minutes": 10080])?.minutes == 10080)
precondition(request("umbra_start", ["allow_battery": true])?.name == "dimlid_start")
precondition(request("dimlid_stop", ["confirm_closed": 1]) == nil)
precondition(request("dimlid_stop", ["confirm_closed": true])?.confirmClosed == true)
precondition(request("dimlid_status", ["minutes": 1]) == nil)
precondition(request("other", [:]) == nil)
print("AwakePlan and MCP checks passed")
