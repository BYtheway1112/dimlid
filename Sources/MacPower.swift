import Foundation
import IOKit.pwr_mgt
import IOKit.ps
import CoreGraphics

struct PowerError: LocalizedError {
    let errorDescription: String?
    init(_ message: String) { errorDescription = message }
}

enum MacPower {
    private static func flag(_ name: String) -> Bool? {
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPMrootDomain"))
        guard service != 0 else { return nil }
        defer { IOObjectRelease(service) }
        let value = IORegistryEntryCreateCFProperty(service, name as CFString, nil, 0)?.takeRetainedValue()
        return (value as? NSNumber)?.boolValue
    }

    static var closed: Bool? { flag("AppleClamshellState") }
    static var sleepDisabled: Bool? { flag("SleepDisabled") }

    static var pluggedIn: Bool? {
        guard let type = IOPSGetProvidingPowerSourceType(nil)?.takeUnretainedValue() else { return nil }
        switch type as String {
        case kIOPSACPowerValue: return true
        case kIOPSBatteryPowerValue: return false
        default: return nil
        }
    }

    static func sleepNow() throws {
        let connection = IOPMFindPowerManagement(mach_port_t(MACH_PORT_NULL))
        guard connection != IO_OBJECT_NULL else { throw PowerError("无法连接系统电源管理。") }
        defer { IOServiceClose(connection) }
        guard IOPMSleepSystem(connection) == kIOReturnSuccess else {
            throw PowerError("Mac 未能进入睡眠，已恢复原来的保活设置。")
        }
    }

    static func setSleepDisabled(_ disabled: Bool) throws {
        guard sleepDisabled != disabled else { return }
        // Noninteractive only. See permissions.sh for the two narrowly scoped rules.
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/sudo")
        process.arguments = ["-n", "/usr/bin/pmset", "-a", "disablesleep", disabled ? "1" : "0"]
        process.standardInput = FileHandle.nullDevice
        process.standardError = FileHandle.nullDevice
        try process.run()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else {
            throw PowerError("需要授权 · 请运行 permissions.sh")
        }
        for _ in 0..<10 {
            if sleepDisabled == disabled { return }
            Thread.sleep(forTimeInterval: 0.03)
        }
        throw PowerError("系统没有确认休眠设置，请稍后重试。")
    }
}

final class DisplayHold {
    private var token: IOPMAssertionID?

    func acquire() throws {
        guard token == nil else { return }
        var id: IOPMAssertionID = 0
        let result = IOPMAssertionCreateWithName(
            kIOPMAssertPreventUserIdleDisplaySleep as CFString,
            IOPMAssertionLevel(kIOPMAssertionLevelOn),
            "DimLid · 保留远程桌面" as CFString, &id
        )
        guard result == kIOReturnSuccess else { throw PowerError("无法保留远程桌面会话。") }
        token = id
    }

    func release() {
        if let token { IOPMAssertionRelease(token) }
        token = nil
    }

    deinit { release() }
}

enum BuiltInPanel {
    private typealias Reader = @convention(c) (CGDirectDisplayID, UnsafeMutablePointer<Float>) -> Int32
    private typealias Writer = @convention(c) (CGDirectDisplayID, Float) -> Int32
    private static let framework = dlopen(
        "/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices",
        RTLD_LOCAL | RTLD_LAZY
    )

    private static func displayID() throws -> CGDirectDisplayID {
        var ids = [CGDirectDisplayID](repeating: 0, count: 16)
        var count: UInt32 = 0
        guard CGGetOnlineDisplayList(UInt32(ids.count), &ids, &count) == .success,
              let id = ids.prefix(Int(count)).first(where: { CGDisplayIsBuiltin($0) != 0 }) else {
            throw PowerError("暂时找不到内建显示屏。")
        }
        return id
    }

    static func read() throws -> Float {
        guard let framework, let symbol = dlsym(framework, "DisplayServicesGetBrightness") else {
            throw PowerError("当前系统无法读取内屏亮度。")
        }
        var value: Float = 0
        guard unsafeBitCast(symbol, to: Reader.self)(try displayID(), &value) == 0,
              (0...1).contains(value) else { throw PowerError("读取内屏亮度失败。") }
        return value
    }

    static func set(_ value: Float) throws {
        guard let framework, let symbol = dlsym(framework, "DisplayServicesSetBrightness"),
              unsafeBitCast(symbol, to: Writer.self)(try displayID(), value) == 0 else {
            throw PowerError("设置内屏亮度失败。")
        }
    }
}
