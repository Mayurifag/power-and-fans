import Darwin

struct Applications {
    private static let controllerName = Array("Macs Fan Control".utf8)
    private static let gameName = Array("dota2\0".utf8)

    let dota2: Bool
    let macsFanControl: Bool

    var shouldControl: Bool {
        dota2 && !macsFanControl
    }

    init() throws {
        var query = [CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0]
        var size = 0
        guard sysctl(&query, 4, nil, &size, nil, 0) == 0 else {
            throw Failure.system("Get process count")
        }
        let stride = MemoryLayout<kinfo_proc>.stride
        let capacity = size / stride + 32
        let processes = try [kinfo_proc](unsafeUninitializedCapacity: capacity) { buffer, count in
            size = buffer.count * stride
            guard sysctl(&query, 4, buffer.baseAddress, &size, nil, 0) == 0 else {
                throw Failure.system("Read process list")
            }
            count = size / stride
        }
        var foundGame = false
        var foundController = false
        for process in processes where process.kp_proc.p_stat != SZOMB {
            withUnsafeBytes(of: process.kp_proc.p_comm) { bytes in
                if bytes.starts(with: Self.controllerName) {
                    foundController = true
                } else if bytes.starts(with: Self.gameName), Self.isDota(process.kp_proc.p_pid) {
                    foundGame = true
                }
            }
        }
        dota2 = foundGame
        macsFanControl = foundController
    }

    private static func isDota(_ pid: pid_t) -> Bool {
        var path = [UInt8](repeating: 0, count: 4096)
        let length = proc_pidpath(pid, &path, UInt32(path.count))
        guard length > 0 else { return false }
        let suffix = "/dota2.app/Contents/MacOS/dota2".utf8
        return path.prefix(Int(length)).suffix(suffix.count).elementsEqual(suffix)
    }
}
