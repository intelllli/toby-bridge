import Combine
import Foundation

/// La liaison sortante vers le relais : une seule connexion, aucun port ouvert sur l'iPhone.
@MainActor
final class TobyLink: ObservableObject {
    static let shared = TobyLink()
    typealias JSON = [String: Any]

    enum State: Equatable { case off, connecting, online, offline }
    struct Entry: Identifiable, Equatable { let id = UUID(); let date = Date(); let text: String; var ok: Bool?; var ms: Int? }

    @Published private(set) var state: State = .off
    @Published private(set) var journal: [Entry] = []
    @Published private(set) var museSeen = TobyConfig.museSeen
    @Published private(set) var paused = false

    private let tools = TobyTools()
    private var loop: Task<Void, Never>?
    private var socket: URLSessionWebSocketTask?
    private var seen: [String] = []
    private let session: URLSession = {
        let c = URLSessionConfiguration.ephemeral
        c.waitsForConnectivity = false
        c.timeoutIntervalForRequest = 60
        return URLSession(configuration: c)
    }()

    func start() {
        guard loop == nil, !TobyConfig.relayURL.isEmpty else { return }
        state = .connecting
        loop = Task { [weak self] in
            var failures = 0
            while !Task.isCancelled {
                guard let self else { return }
                let opened = await self.connectOnce()
                if Task.isCancelled { return }
                failures = opened ? 0 : failures + 1
                self.state = .offline
                let delay = opened ? 0.6 : min(30, pow(2, Double(min(failures, 5))))
                try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
            }
        }
    }
    func stop() {
        loop?.cancel(); loop = nil
        socket?.cancel(with: .goingAway, reason: nil); socket = nil
        state = .off
    }
    func restart() { stop(); start() }

    func setPaused(_ on: Bool) {
        paused = on
        if on { Task { await tools.cancel() } }
    }

    /// Une connexion, jusqu'à sa coupure. Renvoie true si elle a été établie.
    private func connectOnce() async -> Bool {
        guard var parts = URLComponents(string: TobyConfig.relayURL + "/agent") else { return false }
        parts.scheme = "wss"
        guard let url = parts.url else { return false }
        var request = URLRequest(url: url)
        request.setValue(TobyConfig.token, forHTTPHeaderField: "x-agent-token")
        let task = session.webSocketTask(with: request)
        task.maximumMessageSize = 4 << 20
        socket = task
        task.resume()
        defer { task.cancel(with: .goingAway, reason: nil) }
        do {
            try await send(["t": "hello", "v": TobyConfig.version, "tools": TobyTools.definitions], on: task)
        } catch { return false }

        // Le relais répond « pong » sans se réveiller : un silence de 70 s veut dire que la ligne est morte
        var opened = false
        let alive = Alive()
        let beat = Task {
            while !Task.isCancelled {
                try? await task.send(.string("ping"))
                try? await Task.sleep(nanoseconds: 25_000_000_000)
                if await alive.age > 70 { task.cancel(with: .goingAway, reason: nil); return }
            }
        }
        defer { beat.cancel() }
        while !Task.isCancelled {
            guard let message = try? await task.receive() else { return opened }
            await alive.touch()
            if !opened { opened = true; state = .online }
            guard case .string(let text) = message, text != "pong",
                  let object = (try? JSONSerialization.jsonObject(with: Data(text.utf8))) as? JSON,
                  let id = object["id"] as? String, !seen.contains(id) else { continue }
            seen.append(id)
            if seen.count > 200 { seen.removeFirst(100) }
            Task { await self.serve(object, id: id, on: task) }
        }
        return opened
    }

    private actor Alive {
        private var last = Date()
        var age: TimeInterval { Date().timeIntervalSince(last) }
        func touch() { last = Date() }
    }

    private func send(_ object: JSON, on task: URLSessionWebSocketTask) async throws {
        let data = try JSONSerialization.data(withJSONObject: object)
        try await task.send(.string(String(decoding: data, as: UTF8.self)))
    }

    private func serve(_ message: JSON, id: String, on task: URLSessionWebSocketTask) async {
        if !museSeen { museSeen = true; TobyConfig.museSeen = true }
        var result: Any = NSNull()
        if message["t"] as? String == "rpc" { result = await rpc(message["rpc"] as? JSON ?? [:]) ?? NSNull() }
        else { result = await call(message["name"] as? String ?? "", message["arguments"] as? JSON ?? [:]) }
        let reply: JSON = ["t": "result", "id": id, "result": result]
        guard let data = try? JSONSerialization.data(withJSONObject: reply) else { return }
        if data.count < 900_000, (try? await task.send(.string(String(decoding: data, as: UTF8.self)))) != nil { return }
        // Trop gros pour le WebSocket, ou ligne coupée entre-temps : on passe par HTTPS
        guard let url = URL(string: TobyConfig.relayURL + "/result") else { return }
        var request = URLRequest(url: url)
        request.httpMethod = "POST"
        request.httpBody = data
        request.setValue("application/json", forHTTPHeaderField: "content-type")
        request.setValue(TobyConfig.token, forHTTPHeaderField: "x-agent-token")
        for attempt in 0..<3 {
            if let (_, response) = try? await session.data(for: request), (response as? HTTPURLResponse)?.statusCode == 200 { return }
            try? await Task.sleep(nanoseconds: UInt64(400_000_000 << attempt))
        }
    }

    // MARK: - MCP

    private func rpc(_ rpc: JSON) async -> JSON? {
        let id = rpc["id"] ?? NSNull()
        func ok(_ result: JSON) -> JSON { ["jsonrpc": "2.0", "id": id, "result": result] }
        let params = rpc["params"] as? JSON ?? [:]
        switch rpc["method"] as? String ?? "" {
        case "initialize":
            return ok(["protocolVersion": params["protocolVersion"] ?? "2025-06-18", "capabilities": ["tools": JSON()],
                       "serverInfo": ["name": "toby-iphone", "version": TobyConfig.version], "instructions": TobyTools.instructions])
        case "ping": return ok([:])
        case "tools/list": return ok(["tools": TobyTools.definitions])
        case "tools/call":
            let result = await call(params["name"] as? String ?? "", params["arguments"] as? JSON ?? [:])
            var text = result, content: [JSON] = []
            if let image = text.removeValue(forKey: "base64") as? String {
                content.append(["type": "image", "data": image, "mimeType": "image/" + (result["format"] as? String ?? "jpeg")])
            }
            let data = (try? JSONSerialization.data(withJSONObject: text)) ?? Data("{}".utf8)
            content.append(["type": "text", "text": String(decoding: data, as: UTF8.self)])
            return ok(["content": content, "isError": result["ok"] as? Bool == false])
        case let method where method.hasPrefix("notifications/"): return nil
        default: return ["jsonrpc": "2.0", "id": id, "error": ["code": -32601, "message": "Méthode inconnue."] as JSON]
        }
    }

    private func call(_ name: String, _ args: JSON) async -> JSON {
        guard !paused else { return ["ok": false, "code": "paused", "error": "Toby est en pause : l'utilisateur a coupé l'accès."] }
        let entry = Entry(text: Self.describe(name, args))
        journal.insert(entry, at: 0)
        if journal.count > 80 { journal.removeLast() }
        let started = Date()
        let result = await tools.call(name, args)
        if let i = journal.firstIndex(where: { $0.id == entry.id }) {
            journal[i].ok = result["ok"] as? Bool ?? true
            journal[i].ms = Int(Date().timeIntervalSince(started) * 1000)
        }
        return result
    }

    /// Une ligne lisible, sans jamais recopier le texte tapé.
    private static func describe(_ name: String, _ args: JSON) -> String {
        guard name == "do", let steps = args["steps"] as? [JSON] else {
            return ["screen": "Regarde l'écran", "read": "Lit la page", "screenshot": "Prend une capture", "find_app": "Cherche une app", "health": "Dit bonjour"][name] ?? name
        }
        return steps.prefix(4).map { s in
            if let v = s["open"] as? String { return "ouvre \(v.prefix(20))" }
            if let v = s["tap"] as? String { return "touche \(v.prefix(20))" }
            if let v = s["type"] as? String { return "écrit \(v.count) car." }
            if s["url"] != nil { return "ouvre un lien" }
            return ["tap": "touche", "hold": "appuie", "wait": "attend", "gone": "attend", "scroll": "défile", "scroll_to": "cherche", "back": "retour", "home": "accueil"][s.keys.first { $0 != "optional" && $0 != "timeout" } ?? ""] ?? "agit"
        }.joined(separator: ", ") + (steps.count > 4 ? "…" : "")
    }
}
