import Foundation

/// Crée le relais personnel depuis l'iPhone. La clé Cloudflare sert une fois et n'est jamais enregistrée.
enum TobyCloudflare {
    static let scriptName = "toby-bridge-relay-v3"
    static let keyURL = URL(string: "https://dash.cloudflare.com/profile/api-tokens?permissionGroupKeys=%5B%7B%22key%22%3A%22workers_scripts%22%2C%22type%22%3A%22edit%22%7D%5D&accountId=%2A&zoneId=all&name=Toby%20Bridge")!

    struct Failure: LocalizedError { let message: String; var errorDescription: String? { message } }
    private struct APIError: Error { let status: Int; let message: String }

    static func create(key rawKey: String, progress: @MainActor @escaping (String) -> Void) async throws -> String {
        let key = rawKey.trimmingCharacters(in: .whitespacesAndNewlines)
        guard key.count >= 30, key.allSatisfy({ $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "_" || $0 == "-") }) else {
            throw Failure(message: "Cette clé ne ressemble pas à une clé Cloudflare. Recopie-la en entier.")
        }
        guard let file = Bundle.main.url(forResource: "toby-relay", withExtension: "txt"), let script = try? Data(contentsOf: file) else {
            throw Failure(message: "Le code du relais manque dans l'app.")
        }

        func api(_ method: String, _ path: String, body: Data? = nil, type: String = "application/json") async throws -> Any? {
            var request = URLRequest(url: URL(string: "https://api.cloudflare.com/client/v4" + path)!)
            request.httpMethod = method
            request.httpBody = body
            request.setValue("Bearer " + key, forHTTPHeaderField: "Authorization")
            if body != nil { request.setValue(type, forHTTPHeaderField: "Content-Type") }
            let data: Data, response: URLResponse
            do { (data, response) = try await URLSession.shared.data(for: request) } catch { throw Failure(message: "Cloudflare est injoignable. Vérifie ta connexion.") }
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            if (200..<300).contains(status), json?["success"] as? Bool != false { return json?["result"] }
            throw APIError(status: status, message: ((json?["errors"] as? [[String: Any]])?.first?["message"] as? String) ?? "erreur \(status)")
        }
        func json(_ object: [String: Any]) throws -> Data { try JSONSerialization.data(withJSONObject: object) }

        await progress("Je vérifie la clé")
        let accounts: [[String: Any]]
        do { accounts = try await api("GET", "/accounts?per_page=50") as? [[String: Any]] ?? [] }
        catch is APIError { throw Failure(message: "Clé refusée par Cloudflare. Recrée-la avec « Obtenir ma clé ».") }
        guard let account = accounts.first?["id"] as? String else { throw Failure(message: "Cette clé ne donne accès à aucun compte Cloudflare.") }
        guard accounts.count == 1 else { throw Failure(message: "Cette clé ouvre plusieurs comptes Cloudflare. Recrée-la en n'en choisissant qu'un.") }
        let base = "/accounts/" + account

        await progress("Je prépare ton adresse")
        var subdomain = (try? await api("GET", base + "/workers/subdomain") as? [String: Any])?["subdomain"] as? String
        if subdomain == nil {
            let wanted = "toby-" + UUID().uuidString.lowercased().prefix(8)
            do { subdomain = (try await api("PUT", base + "/workers/subdomain", body: json(["subdomain": wanted])) as? [String: Any])?["subdomain"] as? String ?? wanted }
            catch let e as APIError { throw Failure(message: "Cloudflare n'a pas pu créer ton adresse : \(e.message). Ouvre une fois « Workers » dans ton tableau de bord, puis réessaie.") }
        }

        await progress("J'installe le relais")
        do {
            let scripts = (try? await api("GET", base + "/workers/scripts")) as? [[String: Any]] ?? []
            var metadata: [String: Any] = ["main_module": "index.js", "compatibility_date": "2025-09-01", "keep_bindings": ["secret_text"],
                                           "bindings": [["type": "durable_object_namespace", "name": "ROOM", "class_name": "Room"]]]
            if scripts.first(where: { $0["id"] as? String == scriptName })?["migration_tag"] == nil {
                metadata["migrations"] = ["new_tag": "v1", "steps": [["new_sqlite_classes": ["Room"]]]] as [String: Any]
            }
            let boundary = "toby-" + UUID().uuidString
            var form = Data()
            form.append(Data("--\(boundary)\r\nContent-Disposition: form-data; name=\"metadata\"\r\n\r\n".utf8))
            form.append(try json(metadata))
            form.append(Data("\r\n--\(boundary)\r\nContent-Disposition: form-data; name=\"index.js\"; filename=\"index.js\"\r\nContent-Type: application/javascript+module\r\n\r\n".utf8))
            form.append(script)
            form.append(Data("\r\n--\(boundary)--\r\n".utf8))
            _ = try await api("PUT", base + "/workers/scripts/" + scriptName, body: form, type: "multipart/form-data; boundary=" + boundary)
            _ = try await api("POST", base + "/workers/scripts/" + scriptName + "/subdomain", body: json(["enabled": true, "previews_enabled": false]))
        } catch let e as APIError { throw Failure(message: "Cloudflare a refusé : \(e.message)") }

        let address = "https://\(scriptName).\(subdomain ?? "").workers.dev"
        await progress("J'attends que ton adresse réponde")
        for _ in 0..<40 {
            if let (data, _) = try? await URLSession.shared.data(from: URL(string: address + "/")!),
               ((try? JSONSerialization.jsonObject(with: data)) as? [String: Any])?["v"] as? Int == 3 { break }
            try await Task.sleep(nanoseconds: 3_000_000_000)
        }
        return address
    }
}
