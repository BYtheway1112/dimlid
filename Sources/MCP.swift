import AppKit
import Foundation

typealias JSONObject = [String: Any]

struct ControlRequest {
    let name: String
    let minutes: Int?
    let allowBattery: Bool
    let confirmClosed: Bool

    init(_ params: JSONObject) throws {
        guard let rawName = params["name"] as? String else { throw PowerError("缺少操作名。") }
        // Accept calls from local clients registered before the rename.
        let name = rawName.hasPrefix("umbra_") ? "dimlid_" + rawName.dropFirst(6) : rawName
        guard let tool = MCPServer.tools.first(where: { $0.name == name }),
              let args = (params["arguments"] ?? JSONObject()) as? JSONObject,
              Set(args.keys).isSubset(of: tool.properties.keys) else { throw PowerError("操作或参数无效。") }
        self.name = name
        if let raw = args["minutes"] {
            guard let number = raw as? NSNumber, CFGetTypeID(number) != CFBooleanGetTypeID(),
                  let minutes = raw as? Int, (1...10080).contains(minutes) else {
                throw PowerError("时长必须为 1 到 10080 之间的整数分钟。")
            }
            self.minutes = minutes
        } else { minutes = nil }
        func flag(_ key: String) throws -> Bool {
            guard let value = args[key] else { return false }
            guard let number = value as? NSNumber, CFGetTypeID(number) == CFBooleanGetTypeID()
            else { throw PowerError("开关参数必须是布尔值。") }
            return number.boolValue
        }
        allowBattery = try flag("allow_battery")
        confirmClosed = try flag("confirm_closed")
    }
}

// A session-local message port keeps all writes on the menu app's main run loop.
// The stdio process never modifies system power settings independently.
final class LocalControl {
    private static let name = "local.by.LidAwake.control.\(getuid())" as CFString
    private var port: CFMessagePort?
    private var handler: ((ControlRequest) throws -> JSONObject)?

    func start(handler: @escaping (ControlRequest) throws -> JSONObject) {
        self.handler = handler
        var context = CFMessagePortContext(version: 0, info: Unmanaged.passUnretained(self).toOpaque(),
                                           retain: nil, release: nil, copyDescription: nil)
        port = CFMessagePortCreateLocal(nil, Self.name, { _, _, data, info in
            guard let info, let data, CFDataGetLength(data) < 16384 else { return nil }
            let owner = Unmanaged<LocalControl>.fromOpaque(info).takeUnretainedValue()
            let reply: JSONObject
            do {
                guard let params = try JSONSerialization.jsonObject(with: data as Data) as? JSONObject,
                      let handler = owner.handler else { return nil }
                reply = try handler(ControlRequest(params))
            } catch { reply = ["error": error.localizedDescription] }
            guard let result = try? JSONSerialization.data(withJSONObject: reply) else { return nil }
            return Unmanaged.passRetained(result as CFData)
        }, &context, nil)
        if let port, let source = CFMessagePortCreateRunLoopSource(nil, port, 0) {
            CFRunLoopAddSource(CFRunLoopGetMain(), source, .commonModes)
        } else {
            NSLog("DimLid: 本地 MCP 通道不可用")
        }
    }

    static func send(_ params: JSONObject) throws -> JSONObject {
        let request = try ControlRequest(params)
        var port = CFMessagePortCreateRemote(nil, name)
        if port == nil && request.name == "dimlid_start" {
            let launcher = Process()
            launcher.executableURL = URL(fileURLWithPath: "/usr/bin/open")
            launcher.arguments = ["-g", Bundle.main.bundleURL.path]
            launcher.standardInput = FileHandle.nullDevice
            launcher.standardOutput = FileHandle.nullDevice
            try launcher.run()
            launcher.waitUntilExit()
            for _ in 0..<60 {
                port = CFMessagePortCreateRemote(nil, name)
                if port != nil { break }
                Thread.sleep(forTimeInterval: 0.1)
            }
        }
        guard let port else {
            let running = NSRunningApplication.runningApplications(withBundleIdentifier: "local.by.LidAwake")
                .contains { $0.processIdentifier != getpid() }
            if running || request.name == "dimlid_start" { throw PowerError("无法连接本机 DimLid。") }
            return ["running": false, "active": false, "system_sleep_disabled": MacPower.sleepDisabled as Any,
                    "plugged_in": MacPower.pluggedIn as Any, "lid_closed": MacPower.closed as Any]
        }
        let data = try JSONSerialization.data(withJSONObject: params)
        var response: Unmanaged<CFData>?
        let status = CFMessagePortSendRequest(port, 1, data as CFData, 2, 8,
                                              CFRunLoopMode.defaultMode.rawValue, &response)
        guard status == kCFMessagePortSuccess, let bytes = response?.takeRetainedValue(),
              let reply = try JSONSerialization.jsonObject(with: bytes as Data) as? JSONObject else {
            throw PowerError("DimLid 未响应，请先查询当前状态。")
        }
        if let message = reply["error"] as? String { throw PowerError(message) }
        return reply
    }
}

enum MCPServer {
    struct Tool {
        let name: String
        let description: String
        let properties: JSONObject

        var schema: JSONObject {
            ["name": name, "description": description,
             "inputSchema": ["type": "object", "properties": properties, "additionalProperties": false] as JSONObject,
             "annotations": ["readOnlyHint": name == "dimlid_status", "openWorldHint": false,
                             "destructiveHint": name == "dimlid_stop"]]
        }
    }

    static let tools = [
        Tool(name: "dimlid_status", description: "查询本机 Mac 是否防休眠、是否合盖、内屏亮度、供电、运行及剩余时间。不会打开应用。", properties: [:]),
        Tool(name: "dimlid_start", description: "打开 DimLid，让这台 Mac 保持唤醒，合盖自动黑屏并保留远程桌面。每次重新计时，省略 minutes 即不限时。必须检查 active 和 system_sleep_disabled，电池暂停时说明原因。", properties: [
            "minutes": ["type": "integer", "minimum": 1, "maximum": 10080, "description": "本次保持唤醒的分钟数。"] as JSONObject,
            "allow_battery": ["type": "boolean", "description": "用户要求拔电仍保活时，本次允许使用电池。"]
        ]),
        Tool(name: "dimlid_stop", description: "停止本机 DimLid 防休眠，恢复亮度和静音。合盖时会影响远程连接，需要用户明确确认。", properties: [
            "confirm_closed": ["type": "boolean", "description": "只有用户明确同意在合盖时恢复休眠才传 true。"]
        ])
    ]

    static func run() {
        while let line = readLine() {
            autoreleasepool {
                guard let request = try? JSONSerialization.jsonObject(with: Data(line.utf8)) as? JSONObject,
                      let id = request["id"], let method = request["method"] as? String else { return }
                let params = request["params"] as? JSONObject ?? [:]
                var reply: JSONObject = ["jsonrpc": "2.0", "id": id]
                switch method {
                case "initialize":
                    let version = params["protocolVersion"] as? String ?? ""
                    let supported = ["2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25"]
                    reply["result"] = [
                        "protocolVersion": supported.contains(version) ? version : "2025-11-25",
                        "serverInfo": ["name": "dimlid", "version": Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "1.3.0"],
                        "capabilities": ["tools": ["listChanged": false]]
                    ] as JSONObject
                case "ping": reply["result"] = JSONObject()
                case "tools/list": reply["result"] = ["tools": tools.map(\.schema)]
                case "tools/call":
                    do {
                        let result = try LocalControl.send(params)
                        let bytes = try JSONSerialization.data(withJSONObject: result, options: .sortedKeys)
                        let content = ["type": "text", "text": String(decoding: bytes, as: UTF8.self)]
                        reply["result"] = ["content": [content], "structuredContent": result, "isError": false] as JSONObject
                    } catch {
                        let content = ["type": "text", "text": error.localizedDescription]
                        reply["result"] = ["isError": true, "content": [content]] as JSONObject
                    }
                default: reply["error"] = ["code": -32601, "message": "Method not found"] as JSONObject
                }
                if var output = try? JSONSerialization.data(withJSONObject: reply) {
                    output.append(10)
                    FileHandle.standardOutput.write(output)
                }
            }
        }
    }
}
