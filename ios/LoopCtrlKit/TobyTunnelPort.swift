import Darwin
import Foundation
import dnssd

/// Le port du service d'appairage de l'iPhone.
///
/// LoopCtrl suppose 49152. Depuis iOS 27, l'iPhone en choisit un autre à chaque
/// démarrage et l'annonce en Bonjour (`_remotepairing._tcp`). On essaie donc le
/// dernier port connu, puis 49152, puis Bonjour, et en dernier recours on
/// parcourt la plage où iOS pioche. Un port n'est retenu que s'il répond comme
/// le service d'appairage.
enum TobyTunnelPort {
    static let fallback: UInt16 = 49152
    static let host = "10.7.0.1"
    private static let key = "toby.rsdPort"
    private static let lock = NSLock()
    private static var lastScan = Date.distantPast

    static var current: UInt16 {
        let stored = UserDefaults.standard.integer(forKey: key)
        return (1024...65535).contains(stored) ? UInt16(stored) : fallback
    }

    static func find() async -> UInt16? {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .utility).async { continuation.resume(returning: resolve()) }
        }
    }

    /// Bloquant. Sur le fil principal, seuls les ports déjà connus sont essayés.
    @discardableResult static func resolve() -> UInt16? {
        // Le fil principal n'attend jamais une recherche lancée ailleurs : elle peut durer des secondes
        if Thread.isMainThread { guard lock.try() else { return nil } } else { lock.lock() }
        defer { lock.unlock() }
        let known = current == fallback ? [fallback] : [current, fallback]
        for port in known where answers(port) { return keep(port) }
        guard !Thread.isMainThread else { return nil }
        // Ni réponse ni refus : le tunnel est coupé, il n'y a rien à chercher
        guard tunnelAnswers() else { return nil }
        for port in advertised() where !known.contains(port) && answers(port) { return keep(port) }
        guard Date().timeIntervalSince(lastScan) > 90 else { return nil }
        lastScan = Date()
        return scan().map(keep)
    }

    private static func keep(_ port: UInt16) -> UInt16 {
        if port != current { UserDefaults.standard.set(Int(port), forKey: key) }
        return port
    }

    // MARK: - Essai d'un port

    /// Quelque chose, au bout du tunnel, accepte ou refuse-t-il les connexions ?
    private static func tunnelAnswers() -> Bool {
        let (fd, state) = open(fallback)
        guard fd >= 0 else { return false }
        defer { close(fd) }
        if state == 0 || state == ECONNREFUSED { return true }
        guard state == EINPROGRESS else { return false }
        var wait = pollfd(fd: fd, events: Int16(POLLOUT), revents: 0)
        guard poll(&wait, 1, 700) > 0 else { return false }
        let code = error(of: fd)
        return code == 0 || code == ECONNREFUSED
    }

    private static func open(_ port: UInt16) -> (fd: Int32, state: Int32) {
        var address = sockaddr_in()
        address.sin_family = sa_family_t(AF_INET)
        address.sin_port = port.bigEndian
        inet_pton(AF_INET, host, &address.sin_addr)
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        guard fd >= 0 else { return (-1, errno) }
        var on: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
        _ = fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK)
        let result = withUnsafePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) }
        }
        return (fd, result == 0 ? 0 : errno)
    }

    private static func error(of fd: Int32) -> Int32 {
        var code: Int32 = 0
        var size = socklen_t(MemoryLayout<Int32>.size)
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &code, &size)
        return code
    }

    /// Le port répond-il comme le service d'appairage ? Aucune clé n'est échangée.
    static func answers(_ port: UInt16) -> Bool {
        let (fd, state) = open(port)
        guard fd >= 0 else { return false }
        defer { close(fd) }
        guard state == 0 || state == EINPROGRESS else { return false }
        var wait = pollfd(fd: fd, events: Int16(POLLOUT), revents: 0)
        guard poll(&wait, 1, 900) > 0, error(of: fd) == 0 else { return false }

        let magic = Data("RPPairing".utf8)
        let body = Data(#"{"message":{"plain":{"_0":{"request":{"_0":{"handshake":{"_0":{"hostOptions":{"attemptPairVerify":true},"wireProtocolVersion":19}}}}}}},"originatedBy":"host","sequenceNumber":0}"#.utf8)
        var frame = magic
        frame.append(UInt8(body.count >> 8))
        frame.append(UInt8(body.count & 0xff))
        frame.append(body)
        let sent = frame.withUnsafeBytes { send(fd, $0.baseAddress, $0.count, 0) }
        guard sent == frame.count else { return false }
        wait = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        guard poll(&wait, 1, 1500) > 0 else { return false }
        var reply = [UInt8](repeating: 0, count: 256)
        let count = recv(fd, &reply, reply.count, 0)
        return count >= magic.count && Data(reply.prefix(magic.count)) == magic
    }

    // MARK: - Bonjour

    private final class Finder {
        let queue = DispatchQueue(label: "toby.port.bonjour")
        let found = DispatchSemaphore(value: 0)
        var refs: [DNSServiceRef] = []
        var ports: [UInt16] = []
    }

    private static func advertised() -> [UInt16] {
        let finder = Finder()
        let context = Unmanaged.passUnretained(finder).toOpaque()
        let onBrowse: DNSServiceBrowseReply = { _, flags, interface, error, name, type, domain, context in
            guard error == DNSServiceErrorType(kDNSServiceErr_NoError), flags & DNSServiceFlags(kDNSServiceFlagsAdd) != 0,
                  let name, let type, let domain, let context else { return }
            let finder = Unmanaged<Finder>.fromOpaque(context).takeUnretainedValue()
            let onResolve: DNSServiceResolveReply = { _, _, _, error, _, _, port, _, _, context in
                guard error == DNSServiceErrorType(kDNSServiceErr_NoError), let context else { return }
                let finder = Unmanaged<Finder>.fromOpaque(context).takeUnretainedValue()
                let value = UInt16(bigEndian: port)
                if value > 0, !finder.ports.contains(value) { finder.ports.append(value) }
                finder.found.signal()
            }
            var ref: DNSServiceRef?
            if DNSServiceResolve(&ref, 0, interface, name, type, domain, onResolve, context) == DNSServiceErrorType(kDNSServiceErr_NoError), let ref {
                finder.refs.append(ref)
                DNSServiceSetDispatchQueue(ref, finder.queue)
            }
        }
        // L'iPhone ne se voit pas toujours lui-même sur le Wi-Fi : on écoute aussi sa boucle locale
        for interface in [UInt32(0), if_nametoindex("lo0")] {
            finder.queue.sync {
                var ref: DNSServiceRef?
                if DNSServiceBrowse(&ref, 0, interface, "_remotepairing._tcp", nil, onBrowse, context) == DNSServiceErrorType(kDNSServiceErr_NoError), let ref {
                    finder.refs.append(ref)
                    DNSServiceSetDispatchQueue(ref, finder.queue)
                }
            }
        }
        if finder.found.wait(timeout: .now() + 1.2) == .success { Thread.sleep(forTimeInterval: 0.25) }
        return finder.queue.sync {
            // Les résolutions d'abord, les recherches ensuite
            finder.refs.reversed().forEach { DNSServiceRefDeallocate($0) }
            finder.refs.removeAll()
            return finder.ports
        }
    }

    // MARK: - Dernier recours

    private static func scan() -> UInt16? {
        let deadline = Date().addingTimeInterval(12)
        var silentBatches = 0
        for start in stride(from: 49153, through: 65535, by: 100) {
            guard Date() < deadline, silentBatches < 3 else { return nil }
            var pending: [Int32: UInt16] = [:]
            var candidates: [UInt16] = []
            var refused = 0
            for value in start...min(start + 99, 65535) {
                let port = UInt16(value)
                let (fd, state) = open(port)
                guard fd >= 0 else { continue }
                if state == EINPROGRESS { pending[fd] = port; continue }
                close(fd)
                if state == 0 { candidates.append(port) } else if state == ECONNREFUSED { refused += 1 }
            }
            let end = Date().addingTimeInterval(0.5)
            while !pending.isEmpty, Date() < end {
                var list = pending.keys.map { pollfd(fd: $0, events: Int16(POLLOUT), revents: 0) }
                guard poll(&list, nfds_t(list.count), 120) > 0 else { continue }
                for item in list where item.revents != 0 {
                    let code = error(of: item.fd)
                    if let port = pending.removeValue(forKey: item.fd), code == 0 { candidates.append(port) } else { refused += 1 }
                    close(item.fd)
                }
            }
            pending.keys.forEach { close($0) }
            // Aucun port n'accepte ni ne refuse : le tunnel est coupé, inutile d'insister
            silentBatches = refused == 0 && candidates.isEmpty ? silentBatches + 1 : 0
            if let port = candidates.first(where: { answers($0) }) { return port }
            usleep(15_000)
        }
        return nil
    }
}
