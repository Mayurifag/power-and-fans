import Darwin
import Dispatch
import os

@main
@MainActor
enum DotaFans {
    private static let log = Logger(subsystem: "local.dota-fans", category: "service")
    private static var signals: [DispatchSourceSignal] = []

    static func main() {
        do {
            switch Array(CommandLine.arguments.dropFirst()) {
            case [], ["status"]:
                let apps = try Applications()
                print("dota2.app: \(apps.dota2), Macs Fan Control: \(apps.macsFanControl)")
                try Cooling(smc: SMC()).status()
            case ["run"]:
                let controller = try Controller()
                for number in [SIGTERM, SIGINT, SIGHUP] {
                    signal(number, SIG_IGN)
                    let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
                    source.setEventHandler { finish(controller, status: EXIT_SUCCESS) }
                    signals.append(source)
                    source.activate()
                }
                tick(controller)
                dispatchMain()
            case ["recover"]:
                _ = try Controller()
            default:
                throw Failure("Usage: dota-fans [status|run|recover]")
            }
        } catch {
            report(error)
            exit(EXIT_FAILURE)
        }
    }

    private static func tick(_ controller: Controller) {
        do {
            let seconds = try controller.tick()
            DispatchQueue.main.asyncAfter(deadline: .now() + .seconds(seconds)) {
                tick(controller)
            }
        } catch {
            report(error)
            finish(controller, status: EXIT_FAILURE)
        }
    }

    private static func finish(_ controller: Controller, status: Int32) -> Never {
        do {
            try controller.stop()
            exit(status)
        } catch {
            report(error)
            exit(EXIT_FAILURE)
        }
    }

    private static func report(_ error: Error) {
        log.error("\(String(describing: error), privacy: .public)")
        print("dota-fans: \(error)")
    }
}
