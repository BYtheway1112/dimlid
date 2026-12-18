import CoreAudio
import Foundation

// Bind restoration to the output that DimLid muted, even if the default changes.
struct AudioOutput: Codable, Equatable {
    let device: AudioDeviceID
    let uid: String

    static func current() throws -> Self {
        var property = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultOutputDevice,
            mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain
        )
        var device = AudioDeviceID(0)
        var size = UInt32(MemoryLayout.size(ofValue: device))
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &property,
                                         0, nil, &size, &device) == noErr,
              let uid = identifier(of: device) else {
            throw PowerError("无法识别当前音频输出。")
        }
        return Self(device: device, uid: uid)
    }

    private static func identifier(of device: AudioDeviceID) -> String? {
        var property = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDeviceUID,
            mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain
        )
        var result: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout.size(ofValue: result))
        guard AudioObjectGetPropertyData(device, &property, 0, nil, &size, &result) == noErr
        else { return nil }
        return result?.takeRetainedValue() as String?
    }

    private var muteProperty: AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyMute,
                                   mScope: kAudioDevicePropertyScopeOutput,
                                   mElement: kAudioObjectPropertyElementMain)
    }

    func isMuted() throws -> Bool {
        var property = muteProperty
        var value: UInt32 = 0
        var size = UInt32(MemoryLayout.size(ofValue: value))
        guard AudioObjectGetPropertyData(device, &property, 0, nil, &size, &value) == noErr
        else { throw PowerError("当前音频设备不支持系统静音。") }
        return value != 0
    }

    func setMuted(_ muted: Bool) throws {
        guard Self.identifier(of: device) == uid else { return }
        var property = muteProperty
        var value: UInt32 = muted ? 1 : 0
        guard AudioObjectSetPropertyData(device, &property, 0, nil,
                                         UInt32(MemoryLayout.size(ofValue: value)), &value) == noErr
        else { throw PowerError("无法更改当前音频设备的静音状态。") }
    }
}
