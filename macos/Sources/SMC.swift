import Darwin
import IOKit

struct Failure: Error, CustomStringConvertible {
    let description: String

    init(_ message: String) {
        description = message
    }

    static func system(_ operation: String) -> Self {
        Self("\(operation): \(String(cString: strerror(errno)))")
    }
}

private func code(_ name: String) -> UInt32 {
    name.utf8.reduce(0) { ($0 << 8) | UInt32($1) }
}

final class SMC {
    private var connection: io_connect_t = 0
    private var keys: [String: SMCMessage] = [:]

    init() throws {
        let payload = MemoryLayout<SMCMessage>.offset(of: \.value)
        guard MemoryLayout<SMCMessage>.size == 80, payload == 48 else {
            throw Failure("Unexpected AppleSMC message layout")
        }
        var model = [CChar](repeating: 0, count: 64)
        var size = model.count
        guard sysctlbyname("hw.model", &model, &size, nil, 0) == 0 else {
            throw Failure.system("Read Mac model")
        }
        guard model.starts(with: "MacBookPro18,1".utf8CString) else {
            throw Failure("Only MacBookPro18,1 is supported")
        }
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"))
        guard service != 0 else { throw Failure("AppleSMC not found") }
        defer { IOObjectRelease(service) }
        let result = IOServiceOpen(service, mach_task_self_, 0, &connection)
        guard result == kIOReturnSuccess else { throw Failure("Open AppleSMC: \(result)") }
    }

    deinit {
        IOServiceClose(connection)
    }

    func byte(_ name: String) throws -> UInt32 {
        let key = try lookup(name, type: "ui8 ", size: 1)
        return try call(key, name, command: 5).value & 0xFF
    }

    func number(_ name: String) throws -> Float {
        let key = try lookup(name, type: "flt ", size: 4)
        let value = try Float(bitPattern: call(key, name, command: 5).value)
        guard value.isFinite else { throw Failure("Invalid reading: \(name)") }
        return value
    }

    func setManual(_ manual: Bool, fan: Int) throws {
        let name = "F\(fan)Md"
        var key = try lookup(name, type: "ui8 ", size: 1)
        key.value = manual ? 1 : 0
        _ = try call(key, name, command: 6)
    }

    func setTarget(_ rpm: Float, fan: Int) throws {
        let name = "F\(fan)Tg"
        var key = try lookup(name, type: "flt ", size: 4)
        key.value = rpm.bitPattern
        _ = try call(key, name, command: 6)
    }

    func verify(_ failure: String, condition: () throws -> Bool) throws {
        for attempt in 0...10 {
            if attempt > 0 { usleep(100_000) }
            if try condition() { return }
        }
        throw Failure(failure)
    }

    private func lookup(_ name: String, type: String, size: UInt32) throws -> SMCMessage {
        if let key = keys[name], key.type == code(type), key.size == size { return key }
        var key = SMCMessage()
        key.key = code(name)
        let info = try call(key, name, command: 9)
        guard info.size == size, info.type == code(type) else {
            throw Failure("Unexpected format: \(name)")
        }
        key.size = size
        key.type = info.type
        keys[name] = key
        return key
    }

    private func call(_ key: SMCMessage, _ name: String, command: UInt8) throws -> SMCMessage {
        var input = key
        input.command = command
        var output = SMCMessage()
        let size = MemoryLayout<SMCMessage>.size
        var received = size
        let result = IOConnectCallStructMethod(connection, 2, &input, size, &output, &received)
        guard result == kIOReturnSuccess, received == size, output.result == 0 else {
            let detail = "IOKit \(result), firmware \(output.result)"
            throw Failure("SMC \(name) command \(command): \(detail)")
        }
        return output
    }
}
