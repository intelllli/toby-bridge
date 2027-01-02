import Darwin
import Foundation
import UIKit

private var crashFile: Int32 = -1
private var nextExceptionHandler: (@convention(c) (AnyObject?) -> Void)?
private let crashFrames = UnsafeMutablePointer<UInt>.allocate(capacity: 96)

/// Garde la raison d'une fermeture brutale, pour la relire au lancement suivant.
enum TobyCrash {
    private(set) static var previous: String?
    private static var url: URL { FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0].appendingPathComponent("toby-crash.txt") }

    static func install() {
        // Écrire dans une connexion que l'autre côté vient de fermer ne doit pas tuer l'app
        signal(SIGPIPE, SIG_IGN)
        let stopped = TobyBlackBox.open()
        let text = (try? String(contentsOf: url, encoding: .utf8)) ?? ""
        if !text.isEmpty || stopped != nil { previous = report([text, stopped ?? ""].filter { !$0.isEmpty }.joined(separator: "\n")) }
        crashFrames.initialize(repeating: 0, count: 96)
        crashFile = open(url.path, O_WRONLY | O_CREAT | O_TRUNC, 0o600)
        guard crashFile >= 0 else { return }
        watchExceptions()
        // Une pile de secours : sans elle, un débordement de pile ne laisserait aucune trace
        var spare = stack_t()
        spare.ss_sp = UnsafeMutableRawPointer.allocate(byteCount: 65_536, alignment: 16)
        spare.ss_size = 65_536
        sigaltstack(&spare, nil)
        for code in [SIGABRT, SIGILL, SIGTRAP, SIGSEGV, SIGBUS, SIGFPE] {
            var action = sigaction()
            action.sa_flags = SA_ONSTACK | SA_SIGINFO
            action.__sigaction_u.__sa_sigaction = { code, _, context in
                var line: (UInt8, UInt8, UInt8, UInt8) = (83, UInt8(48 + code / 10), UInt8(48 + code % 10), 10)   // « S06 »
                withUnsafeBytes(of: &line) { _ = write(crashFile, $0.baseAddress, 4) }
                #if arch(arm64)
                // Sur la pile de secours, backtrace() ne voit rien : on part des registres du fil qui a planté
                if let state = context?.assumingMemoryBound(to: ucontext_t.self).pointee.uc_mcontext?.pointee.__ss {
                    let depth = TobyBlackBox.walk(pc: UInt(state.__pc), lr: UInt(state.__lr), fp: UInt(state.__fp), into: crashFrames)
                    backtrace_symbols_fd(UnsafeRawPointer(crashFrames).assumingMemoryBound(to: UnsafeMutableRawPointer?.self), Int32(depth), crashFile)
                }
                #endif
                signal(code, SIG_DFL)
                raise(code)
            }
            sigaction(code, &action, nil)
        }
    }

    /// LiveContainer neutralise NSSetUncaughtExceptionHandler : on passe par le niveau du dessous.
    private static func watchExceptions() {
        typealias Handler = @convention(c) (AnyObject?) -> Void
        typealias Setter = @convention(c) (Handler?) -> Handler?
        guard let symbol = dlsym(UnsafeMutableRawPointer(bitPattern: -2), "objc_setUncaughtExceptionHandler") else { return }
        nextExceptionHandler = unsafeBitCast(symbol, to: Setter.self)({ object in
            if let exception = object as? NSException {
                let text = "\(exception.name.rawValue) : \(exception.reason ?? "")\n" + exception.callStackSymbols.prefix(40).joined(separator: "\n") + "\n"
                _ = Array(text.utf8).withUnsafeBytes { write(crashFile, $0.baseAddress, $0.count) }
            }
            nextExceptionHandler?(object)
        })
    }

    static func forget() { previous = nil }

    private static func report(_ text: String) -> String {
        var out = "Toby \(TobyConfig.version), iOS \(UIDevice.current.systemVersion), \(DeviceInfo.modelIdentifier)\n\(text.prefix(7000))"
        // Le journal le plus récent est celui du lancement qui s'est mal terminé
        if let directory = AppLog.directory,
           let last = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil))?
            .filter({ $0.lastPathComponent.hasPrefix("loopctrl-app-") && !$0.lastPathComponent.hasSuffix("pid\(getpid()).log") })
            .max(by: { $0.lastPathComponent < $1.lastPathComponent }),
           let log = try? String(contentsOf: last, encoding: .utf8) {
            let tail = log.split(separator: "\n").suffix(60).joined(separator: "\n")
            out += "\n--- journal ---\n" + tail.replacingOccurrences(of: #"\b\d{6}\b"#, with: "••••••", options: .regularExpression)
        }
        return out
    }
}
