import Darwin
import Foundation
import UIKit

private var crashFile: Int32 = -1
private let crashFrames = UnsafeMutablePointer<UnsafeMutableRawPointer?>.allocate(capacity: 96)

/// Garde la raison d'une fermeture brutale, pour la relire au lancement suivant.
enum TobyCrash {
    private(set) static var previous: String?
    private static var url: URL { FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0].appendingPathComponent("toby-crash.txt") }

    static func install() {
        // Écrire dans une connexion que l'autre côté vient de fermer ne doit pas tuer l'app
        signal(SIGPIPE, SIG_IGN)
        if let text = try? String(contentsOf: url, encoding: .utf8), !text.isEmpty { previous = report(text) }
        crashFrames.initialize(repeating: nil, count: 96)
        crashFile = open(url.path, O_WRONLY | O_CREAT | O_TRUNC, 0o600)
        guard crashFile >= 0 else { return }
        NSSetUncaughtExceptionHandler { exception in
            let text = "\(exception.name.rawValue) : \(exception.reason ?? "")\n" + exception.callStackSymbols.prefix(40).joined(separator: "\n") + "\n"
            _ = Array(text.utf8).withUnsafeBytes { write(crashFile, $0.baseAddress, $0.count) }
        }
        for code in [SIGABRT, SIGILL, SIGTRAP, SIGSEGV, SIGBUS, SIGFPE] {
            signal(code) { code in
                var line: (UInt8, UInt8, UInt8, UInt8) = (83, UInt8(48 + code / 10), UInt8(48 + code % 10), 10)   // « S06 »
                withUnsafeBytes(of: &line) { _ = write(crashFile, $0.baseAddress, 4) }
                backtrace_symbols_fd(crashFrames, backtrace(crashFrames, 96), crashFile)
                signal(code, SIG_DFL)
                raise(code)
            }
        }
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
            let tail = log.split(separator: "\n").suffix(40).joined(separator: "\n")
            out += "\n--- journal ---\n" + tail.replacingOccurrences(of: #"\b\d{6}\b"#, with: "••••••", options: .regularExpression)
        }
        return out
    }
}
