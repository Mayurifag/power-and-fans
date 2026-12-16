import Foundation

private struct Fan {
    let index: Int
    let minimum: Float
    let maximum: Float

    init(index: Int, smc: SMC) throws {
        self.index = index
        minimum = try smc.number("F\(index)Mn")
        maximum = try smc.number("F\(index)Mx")
        guard minimum > 0, maximum > minimum, maximum < 10_000 else {
            throw Failure("Invalid fan \(index) limits: \(minimum)...\(maximum)")
        }
    }

    func target(at temperature: Float) -> Float {
        let fraction = min(1, max(0, (temperature - 46) / (78 - 46)))
        return (minimum + fraction * (maximum - minimum)).rounded()
    }
}

struct Cooling {
    private static let cores = [
        "Tp09", "Tp0T", "Tp01", "Tp05", "Tp0D", "Tp0H", "Tp0L", "Tp0P", "Tp0X", "Tp0b"
    ]
    let smc: SMC
    private let fans: [Fan]

    init(smc: SMC) throws {
        self.smc = smc
        guard try smc.byte("FNum") == 2 else { throw Failure("Expected two fans") }
        fans = try [0, 1].map { try Fan(index: $0, smc: smc) }
    }

    private func temperature() throws -> Float {
        var total: Float = 0
        for key in Self.cores {
            let reading = try smc.number(key)
            guard (1...125).contains(reading) else {
                throw Failure("Invalid temperature \(key): \(reading)")
            }
            total += reading
        }
        return total / Float(Self.cores.count)
    }

    func status() throws {
        let average = try temperature()
        print(String(format: "CPU average %.2f°C", average))
        for fan in fans {
            let index = fan.index
            let mode = try smc.byte("F\(index)Md")
            let actual = try smc.number("F\(index)Ac")
            let current = try smc.number("F\(index)Tg")
            let label = mode == 0 ? "automatic" : "manual (\(mode))"
            let target = fan.target(at: average)
            let format = "%.0f RPM, target %.0f, curve %.0f"
            let speeds = String(format: format, actual, current, target)
            print("Fan \(index) \(label): \(speeds)")
        }
    }

    func update(beforeTakingControl: (() throws -> Void)? = nil) throws {
        let starting = beforeTakingControl != nil
        let average = try temperature()
        let targets = fans.map { $0.target(at: average) }
        let changes = try fans.filter { fan in
            let index = fan.index
            let mode = try smc.byte("F\(index)Md")
            guard mode == (starting ? 0 : 1) else {
                if starting { throw Failure("Fan \(index) is already under manual control") }
                throw Failure("Lost control of fan \(index)")
            }
            let current = try smc.number("F\(index)Tg")
            return starting || current != targets[index]
        }
        guard !changes.isEmpty else { return }
        try beforeTakingControl?()
        for fan in changes {
            if starting { try smc.setManual(true, fan: fan.index) }
            try smc.setTarget(targets[fan.index], fan: fan.index)
        }
        try smc.verify("Fan mode or target did not take effect") {
            try matches(targets)
        }
    }

    private func matches(_ targets: [Float]) throws -> Bool {
        for fan in fans {
            let index = fan.index
            guard try smc.byte("F\(index)Md") == 1 else { return false }
            let current = try smc.number("F\(index)Tg")
            if abs(current - targets[index]) > 5 { return false }
        }
        return true
    }
}
