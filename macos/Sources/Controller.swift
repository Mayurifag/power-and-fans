import Darwin
import os

private let log = Logger(subsystem: "local.dota-fans", category: "controller")

final class Controller {
    private let state: Int32
    private var cooling: Cooling?

    init() throws {
        guard geteuid() == 0 else { throw Failure("Fan control requires root") }
        let flags = O_CREAT | O_RDWR | O_EXLOCK | O_NONBLOCK | O_NOFOLLOW
        state = open("/private/var/run/local.dota-fans", flags, 0o600)
        guard state >= 0 else { throw Failure.system("Lock fan controller") }
        let pending = lseek(state, 0, SEEK_END)
        guard pending >= 0 else { throw Failure.system("Read recovery state") }
        if pending > 0 { try restore() }
    }

    deinit {
        close(state)
    }

    func tick() throws -> Int {
        guard try Applications().shouldControl else {
            try stop()
            return 5
        }
        if let cooling {
            try cooling.update()
        } else {
            let session = try Cooling(smc: SMC())
            try session.update {
                try self.recordManual(true)
                self.cooling = session
            }
            log.notice("dota2.app running. Fan curve active.")
        }
        return 2
    }

    func stop() throws {
        if cooling != nil { try restore() }
    }

    private func recordManual(_ active: Bool) throws {
        guard ftruncate(state, active ? 1 : 0) == 0 else {
            throw Failure.system("Save recovery state")
        }
    }

    private func restore() throws {
        let smc = try cooling?.smc ?? SMC()
        var failures: [String] = []
        for index in 0...1 {
            do {
                try smc.setManual(false, fan: index)
                try smc.verify("Fan \(index) still in manual mode") {
                    try smc.byte("F\(index)Md") == 0
                }
            } catch {
                failures.append(String(describing: error))
            }
        }
        guard failures.isEmpty else { throw Failure(failures.joined(separator: "; ")) }
        try recordManual(false)
        cooling = nil
        log.notice("Automatic fan control restored.")
    }
}
