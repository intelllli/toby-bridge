// Réécrit pour Toby Bridge (voir NOTICE-TOBY.md). Annonce et relais d'après l'idée de Locus (MIT).
import Foundation
import IDevice
import Network
import UIKit
import UserNotifications

/// L'appairage d'iOS 27, fait depuis l'iPhone lui-même : Toby joue l'ordinateur que
/// Réglages › Mode développeur propose d'appairer.
///
/// Règle de ce fichier : rien d'autre que l'affichage sur le fil principal. Annonce Bonjour, réseau,
/// son et notifications passent par des services d'iOS qui peuvent mettre des secondes à répondre ;
/// appelés depuis le fil principal, ils figent l'app et iOS finit par la fermer.
@MainActor
final class OnDevicePairing: ObservableObject {
    static let shared = OnDevicePairing()

    static var isSupported: Bool {
        if #available(iOS 27, *) { return true }
        return false
    }

    /// Le nom affiché par Réglages.
    nonisolated static let hostName = "Toby"

    enum Phase: Equatable {
        case idle
        case waiting
        case showPin(String)
        case paired
        case failed(String)
    }

    @Published private(set) var phase: Phase = .idle {
        didSet {
            TobyBlackBox.pairing = isRunning
            #if targetEnvironment(simulator)
            // Le faux iPhone de Scripts/essai-simulateur.sh lit le code ici
            if case .showPin(let pin) = phase { try? pin.write(to: FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0].appendingPathComponent("essai-code.txt"), atomically: true, encoding: .utf8) }
            #endif
            if case .showPin = phase { loopctrlLog("Pairing phase → code shown") } else { loopctrlLog("Pairing phase → \(phase)") }
        }
    }
    /// Réglages peut voir Toby.
    @Published private(set) var visible = false
    /// iOS refuse l'accès au réseau local.
    @Published private(set) var denied = false

    var isRunning: Bool {
        switch phase {
        case .waiting, .showPin: return true
        default: return false
        }
    }

    private var attempt: PairingAttempt?
    private var restarts = 0
    private var stopping = false
    private var backgroundTask = UIBackgroundTaskIdentifier.invalid
    private let location = TobyLocationAwake()
    /// iOS a endormi Toby pendant l'appairage : le dire, au lieu de laisser l'écran faire semblant d'attendre.
    @Published private(set) var sleptFor: Double?

    private init() {
        TobyBlackBox.onWake = { seconds in
            Task { @MainActor in OnDevicePairing.shared.woke(after: seconds) }
        }
    }

    /// iOS reprend pour de bon les connexions d'une app endormie : Réglages montre encore « Toby »,
    /// mais plus personne ne répond. On repart donc d'une annonce neuve, sans rien demander.
    private func woke(after seconds: Double) {
        guard isRunning, !stopping else { return }
        sleptFor = seconds
        loopctrlLog("Pairing: starting over after sleeping")
        if case .showPin = phase { Notice.withdraw(.pin); phase = .waiting }
        restarts = 0
        attempt?.cancel()
    }

    func start() {
        guard Self.isSupported, !isRunning else { return }
        restarts = 0
        stopping = false
        denied = false
        sleptFor = nil
        phase = .waiting
        Notice.prepare()
        stayAwake(true)
        listen()
    }

    func stop() {
        guard isRunning else { return }
        stopping = true
        attempt?.cancel()
    }

    private func listen() {
        visible = false
        let attempt = PairingAttempt { [weak self] id, event in self?.handle(event, from: id) }
        self.attempt = attempt
        attempt.run()
        loopctrlLog("Pairing: listener starting")
    }

    private func handle(_ event: PairingAttempt.Event, from id: UUID) {
        guard let attempt, attempt.id == id else { return }
        switch event {
        case .published(let port):
            visible = true
            denied = false
            loopctrlLog("Pairing: published, port \(port)")
        case .denied:
            denied = true
            loopctrlLog("Pairing: local network denied")
        case .pin(let pin):
            guard isRunning, !stopping else { return }
            phase = .showPin(pin)
            Notice.post(.pin, title: L10n.t(.pairPinTitle), body: String(format: L10n.t(.pairPinBody), pin))
        case .ended(let result):
            self.attempt = nil
            visible = false
            Notice.withdraw(.pin)
            conclude(result)
        }
    }

    private func conclude(_ result: Result<Data, Error>) {
        switch result {
        case .success(let record):
            do {
                try PairingFileStore.store(record)
                finish(.paired)
                NotificationCenter.default.post(name: PairingFileStore.didImport, object: nil)
                Notice.post(.done, title: L10n.t(.pairDoneTitle), body: L10n.t(.pairDoneBody))
            } catch { finish(.failed(error.localizedDescription)) }
        case .failure(let error):
            if stopping { return finish(.idle) }
            loopctrlLog("Pairing: attempt ended: \(error.localizedDescription)")
            if case .showPin = phase {
                return finish(.failed("Le code n'a pas été accepté, ou Réglages a coupé. Relance l'appairage et entre le nouveau code."))
            }
            // Rien n'était commencé : on se remet à l'écoute, sans rien demander
            restarts += 1
            guard restarts <= 10 else { return finish(.failed("L'appairage n'arrive pas à démarrer : \(error.localizedDescription)")) }
            Task { @MainActor in
                try? await Task.sleep(nanoseconds: 700_000_000)
                guard isRunning, self.attempt == nil else { return }
                if stopping { finish(.idle) } else { listen() }
            }
        }
    }

    private func finish(_ phase: Phase) {
        self.phase = phase
        stayAwake(false)
    }

    /// Réglages passe devant pendant l'appairage : le son muet garde Toby éveillé, et le délai
    /// d'arrière-plan couvre les secondes où il démarre.
    private func stayAwake(_ on: Bool) {
        UIApplication.shared.isIdleTimerDisabled = on
        if on {
            SilentAudioKeepAlive.shared.start()
            location.start()
            guard backgroundTask == .invalid else { return }
            backgroundTask = UIApplication.shared.beginBackgroundTask(withName: "toby.appairage") { [weak self] in
                MainActor.assumeIsolated { self?.endBackgroundTask() }
            }
        } else {
            location.stop()
            // Le moteur, s'il tourne, partage cette session audio : on la lui laisse
            if !InProcessRunner.bootstrapped { SilentAudioKeepAlive.shared.stop() }
            endBackgroundTask()
        }
    }

    private func endBackgroundTask() {
        guard backgroundTask != .invalid else { return }
        UIApplication.shared.endBackgroundTask(backgroundTask)
        backgroundTask = .invalid
    }
}

// MARK: - Une tentative

/// Un appel bloquant à idevice, sur son propre fil, et l'annonce qui va avec. Les rappels C ne peuvent
/// rien capturer : ils retrouvent la tentative par `context`, gardée en vie jusqu'au retour de l'appel.
private final class PairingAttempt: @unchecked Sendable {
    enum Event {
        case published(UInt16)
        case denied
        case pin(String)
        case ended(Result<Data, Error>)
    }

    let id = UUID()
    private let deliver: @MainActor (UUID, Event) -> Void
    private let token: OpaquePointer?
    private let beacon = PairingBeacon()

    init(deliver: @escaping @MainActor (UUID, Event) -> Void) {
        self.deliver = deliver
        token = pairable_host_cancel_new()
    }

    /// Libéré ici, et pas à la fin de l'attente : « Arrêter » pouvait encore s'en servir juste après.
    deinit { if let token { pairable_host_cancel_free(token) } }

    func run() {
        let context = Unmanaged.passRetained(self)
        let worker = Thread { [self] in
            let result = accept(context: context.toOpaque())
            beacon.stop()
            send(.ended(result))
            context.release()
        }
        worker.name = "toby.appairage"
        worker.stackSize = 4 << 20
        worker.qualityOfService = .userInitiated
        worker.start()
    }

    func cancel() {
        if let token { pairable_host_cancel_signal(token) }
    }

    fileprivate func send(_ event: Event) {
        let deliver = self.deliver, id = self.id
        DispatchQueue.main.async { MainActor.assumeIsolated { deliver(id, event) } }
    }

    fileprivate func listening(instance: String, port: UInt16, txt: [String: String]) {
        beacon.start(instance: instance, txt: txt, target: port) { [weak self] event in
            switch event {
            case .ready(let port): self?.send(.published(port))
            case .denied: self?.send(.denied)
            case .failed(let why):
                loopctrlLog("Pairing: \(why)")
                self?.cancel()
            }
        }
    }

    private func accept(context: UnsafeMutableRawPointer) -> Result<Data, Error> {
        var record: OpaquePointer?
        let failure = OnDevicePairing.hostName.withCString { name in
            pairable_host_accept_unadvertised(name, nil, 0, onListening, onPin, context, token, nil, nil, &record)
        }
        if let failure { return .failure(Self.error("Appairage", failure)) }
        guard let record else { return .failure(DDIError.ffi("Appairage", "aucun fichier reçu")) }
        defer { rp_pairing_file_free(record) }

        var bytes: UnsafeMutablePointer<UInt8>?
        var count: UInt = 0
        if let failure = rp_pairing_file_to_bytes(record, &bytes, &count) {
            return .failure(Self.error("Lecture du nouvel appairage", failure))
        }
        guard let bytes, count > 0 else { return .failure(DDIError.ffi("Lecture du nouvel appairage", "vide")) }
        defer { idevice_data_free(bytes, count) }
        return .success(Data(UnsafeBufferPointer(start: bytes, count: Int(count))))
    }

    private static func error(_ operation: String, _ raw: UnsafeMutablePointer<IdeviceFfiError>) -> Error {
        defer { idevice_error_free(raw) }
        return DDIError.ffi(operation, raw.pointee.message.map { String(cString: $0) } ?? "code \(raw.pointee.code)")
    }

    static func from(_ context: UnsafeMutableRawPointer?) -> PairingAttempt? {
        context.map { Unmanaged<PairingAttempt>.fromOpaque($0).takeUnretainedValue() }
    }
}

private func onListening(_ instance: UnsafePointer<CChar>?, _ port: UInt16,
                         _ keys: UnsafePointer<UnsafePointer<CChar>?>?,
                         _ values: UnsafePointer<UnsafePointer<CChar>?>?,
                         _ count: UInt, _ context: UnsafeMutableRawPointer?) {
    guard let attempt = PairingAttempt.from(context), let instance else { return }
    var txt: [String: String] = [:]
    for i in 0..<Int(count) {
        if let key = keys?[i], let value = values?[i] { txt[String(cString: key)] = String(cString: value) }
    }
    attempt.listening(instance: String(cString: instance), port: port, txt: txt)
}

private func onPin(_ pin: UnsafePointer<CChar>?, _ context: UnsafeMutableRawPointer?) {
    guard let attempt = PairingAttempt.from(context), let pin else { return }
    attempt.send(.pin(String(cString: pin)))
}

// MARK: - Annonce et relais

/// Annonce Toby à Réglages avec Network.framework et fait suivre la connexion à idevice sur la boucle
/// locale. idevice n'accepte qu'une connexion : on ne la lui passe qu'au premier octet reçu, pour
/// qu'une connexion d'essai vide ne gâche pas l'appairage. Tout se passe sur `queue`.
private final class PairingBeacon: @unchecked Sendable {
    enum Event { case ready(UInt16), denied, failed(String) }

    private let queue = DispatchQueue(label: "toby.appairage.reseau", qos: .userInitiated)
    private var listener: NWListener?
    private var waiting: [ObjectIdentifier: NWConnection] = [:]
    private var inbound: NWConnection?
    private var outbound: NWConnection?

    func start(instance: String, txt: [String: String], target: UInt16, report: @escaping (Event) -> Void) {
        queue.async { [self] in
            guard let port = NWEndpoint.Port(rawValue: target) else { return report(.failed("bad port")) }
            let listener: NWListener
            let parameters = NWParameters.tcp
            parameters.includePeerToPeer = true
            do { listener = try NWListener(using: parameters) } catch { return report(.failed("listener: \(error)")) }
            listener.service = NWListener.Service(name: instance, type: "_remotepairing-pairable-host._tcp",
                                                  domain: "local", txtRecord: NWTXTRecord(txt))
            listener.stateUpdateHandler = { state in
                switch state {
                case .waiting(let error), .failed(let error):
                    if case .dns(let code) = error, code == -65570 { report(.denied) }
                    else if case .failed = state { report(.failed("listener: \(error)")) }
                default: break
                }
            }
            listener.serviceRegistrationUpdateHandler = { [weak listener] change in
                if case .add = change { report(.ready(listener?.port?.rawValue ?? 0)) }
            }
            listener.newConnectionHandler = { [weak self] in self?.greet($0, target: port) }
            listener.start(queue: queue)
            self.listener = listener
        }
    }

    func stop() {
        queue.async { [self] in
            listener?.cancel()
            listener = nil
            waiting.values.forEach { $0.cancel() }
            waiting.removeAll()
            // idevice rend la main juste après son dernier message : on lui laisse le temps d'arriver à Réglages
            let sides = [inbound, outbound]
            queue.asyncAfter(deadline: .now() + 2) { sides.forEach { $0?.cancel() } }
        }
    }

    private func greet(_ connection: NWConnection, target: NWEndpoint.Port) {
        guard inbound == nil else { return connection.cancel() }
        let key = ObjectIdentifier(connection)
        waiting[key] = connection
        connection.stateUpdateHandler = { [weak self] state in
            switch state {
            case .failed, .cancelled: self?.waiting[key] = nil
            default: break
            }
        }
        connection.start(queue: queue)
        connection.receive(minimumIncompleteLength: 1, maximumLength: 65_536) { [weak self] data, _, done, error in
            guard let self, self.waiting[key] != nil else { return }
            self.waiting[key] = nil
            guard let data, !data.isEmpty, error == nil, self.inbound == nil, self.listener != nil else { return connection.cancel() }
            self.join(connection, target: target, first: data, ended: done)
        }
    }

    private func join(_ connection: NWConnection, target: NWEndpoint.Port, first: Data, ended: Bool) {
        loopctrlLog("Pairing: Settings connected")
        let local = NWConnection(host: .ipv4(.loopback), port: target, using: .tcp)
        inbound = connection
        outbound = local
        let close = { connection.cancel(); local.cancel() }
        for side in [connection, local] {
            side.stateUpdateHandler = { if case .failed = $0 { close() } }
        }
        local.start(queue: queue)
        local.send(content: first, completion: .contentProcessed { if $0 != nil { close() } })
        if ended { return close() }
        Self.pump(from: connection, to: local, close: close)
        Self.pump(from: local, to: connection, close: close)
    }

    private static func pump(from: NWConnection, to: NWConnection, close: @escaping () -> Void) {
        from.receive(minimumIncompleteLength: 1, maximumLength: 65_536) { data, _, done, error in
            guard let data, !data.isEmpty else {
                // Ce côté a fini : on laisse partir ce qui reste avant de fermer
                return to.send(content: nil, contentContext: .finalMessage, isComplete: true, completion: .contentProcessed { _ in close() })
            }
            to.send(content: data, completion: .contentProcessed { failure in
                if failure != nil || error != nil || done { close() } else { pump(from: from, to: to, close: close) }
            })
        }
    }
}

// MARK: - Notifications

/// Le code d'appairage, affiché par-dessus Réglages.
private enum Notice: String {
    case pin = "toby.appairage.code"
    case done = "toby.appairage.fini"

    private static let queue = DispatchQueue(label: "toby.appairage.notifications", qos: .userInitiated)

    /// Dans LiveContainer, iOS n'affiche que les notifications faites au nom de LiveContainer.
    /// Sans ça, le code n'apparaîtrait pas pendant que tu es dans Réglages.
    static func prepare() {
        queue.async {
            let center = UNUserNotificationCenter.current()
            let selector = NSSelectorFromString("setBundleIdentifier:")
            if TobyHost.isGuest, let host = TobyHost.bundleIdentifier, center.responds(to: selector) {
                center.perform(selector, with: host)
            }
            center.requestAuthorization(options: [.alert, .sound]) { granted, error in
                loopctrlLog("Pairing: notifications \(granted ? "allowed" : "off")\(error.map { " (\($0.localizedDescription))" } ?? "")")
            }
        }
    }

    static func post(_ notice: Notice, title: String, body: String) {
        queue.async {
            let content = UNMutableNotificationContent()
            content.title = title
            content.body = body
            content.sound = .default
            content.interruptionLevel = .timeSensitive
            UNUserNotificationCenter.current().add(UNNotificationRequest(identifier: notice.rawValue, content: content, trigger: nil)) { error in
                if let error { loopctrlLog("Pairing: notification refused: \(error.localizedDescription)") }
            }
        }
    }

    static func withdraw(_ notice: Notice) {
        queue.async { UNUserNotificationCenter.current().removeDeliveredNotifications(withIdentifiers: [notice.rawValue]) }
    }
}
