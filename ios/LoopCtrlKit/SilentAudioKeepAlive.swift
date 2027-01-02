// Modifié pour Toby Bridge (voir NOTICE-TOBY.md).
import AVFoundation
import Foundation

/// Garde l'app éveillée en arrière-plan avec un son presque muet, mêlé aux autres sons.
///
/// iOS arrête parfois ce son sans prévenir (appel, Siri, AirPods, autre app) et endort alors l'app en
/// quelques secondes. Il est donc vérifié toutes les 2 secondes et relancé. Tout se passe sur `queue`.
final class SilentAudioKeepAlive {
    static let shared = SilentAudioKeepAlive()

    private let queue = DispatchQueue(label: "loopctrl.silent-audio")
    private var player: AVAudioPlayer?
    private var check: DispatchSourceTimer?
    private var observer: NSObjectProtocol?
    private var wanted = false
    private var failures = 0

    private init() {}

    /// Ce fichier sert aussi au moteur, qui a son propre journal.
    static var log: (String) -> Void = { _ in }

    /// Lu depuis n'importe quel fil, pour le journal.
    private(set) var state = "arrêté"

    func start() {
        queue.async { [self] in
            guard !wanted else { return }
            wanted = true
            failures = 0
            play(because: nil)
            // Après une remise à zéro du service audio, l'ancien lecteur ne jouera plus jamais
            observer = NotificationCenter.default.addObserver(forName: AVAudioSession.mediaServicesWereResetNotification, object: nil, queue: nil) { [weak self] _ in
                self?.queue.async { self?.player = nil }
            }
            let timer = DispatchSource.makeTimerSource(queue: queue)
            timer.schedule(deadline: .now() + 2, repeating: 2, leeway: .milliseconds(200))
            timer.setEventHandler { [weak self] in
                guard let self, self.wanted, self.player?.isPlaying != true else { return }
                self.play(because: "il s'était arrêté")
            }
            timer.resume()
            check = timer
        }
    }

    func stop() {
        queue.async { [self] in
            guard wanted else { return }
            wanted = false
            check?.cancel()
            check = nil
            player?.stop()
            player = nil
            state = "arrêté"
            if let observer { NotificationCenter.default.removeObserver(observer) }
            observer = nil
            try? AVAudioSession.sharedInstance().setActive(false, options: [.notifyOthersOnDeactivation])
        }
    }

    private func play(because reason: String?) {
        do {
            let session = AVAudioSession.sharedInstance()
            try session.setCategory(.playback, mode: .default, options: [.mixWithOthers])
            try session.setActive(true)
            let player = try self.player ?? AVAudioPlayer(data: Self.silentWAV())
            player.numberOfLoops = -1
            // Pas zéro : à volume nul, iOS peut considérer que rien ne joue
            player.volume = 0.01
            player.prepareToPlay()
            guard player.play() else { throw CocoaError(.featureUnsupported) }
            self.player = player
            failures = 0
            state = "joue"
            if let reason { Self.log("Son de maintien relancé : \(reason)") }
        } catch {
            failures += 1
            state = "refusé"
            if failures <= 3 { Self.log("Son de maintien refusé : \(error.localizedDescription)") }
        }
    }

    /// Une seconde de silence, 8 kHz, 16 bits, mono.
    private static func silentWAV() -> Data {
        let rate: UInt32 = 8_000, size = rate * 2
        var data = Data()
        func put<T: FixedWidthInteger>(_ value: T) { withUnsafeBytes(of: value.littleEndian) { data.append(contentsOf: $0) } }
        data.append(contentsOf: Array("RIFF".utf8)); put(36 + size)
        data.append(contentsOf: Array("WAVEfmt ".utf8)); put(UInt32(16))
        put(UInt16(1)); put(UInt16(1)); put(rate); put(rate * 2); put(UInt16(2)); put(UInt16(16))
        data.append(contentsOf: Array("data".utf8)); put(size)
        data.append(Data(count: Int(size)))
        return data
    }
}
