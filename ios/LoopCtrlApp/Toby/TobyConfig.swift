import Foundation
import UIKit

/// Réglages de Toby. Le jeton vit dans le trousseau, jamais dans les préférences.
enum TobyConfig {
    static let version = "3.2.2"

    /// Lancé dans LiveContainer ? L'app emprunte alors les droits de LiveContainer, qui n'a ni
    /// l'annonce Bonjour de l'appairage ni un moteur de test signé à son nom.
    static let isGuest: Bool = {
        #if targetEnvironment(simulator)
        return UserDefaults.standard.bool(forKey: "TobyInvite")
        #else
        return !Bundle.main.bundlePath.contains("/Bundle/Application/")
        #endif
    }()

    private static let tokenAccount = "toby-relay-token"
    private static var defaults: UserDefaults { .standard }

    static var relayURL: String {
        get { defaults.string(forKey: "toby.relay") ?? "" }
        set { defaults.set(clean(newValue), forKey: "toby.relay") }
    }
    static var museSeen: Bool {
        get { defaults.bool(forKey: "toby.museSeen") }
        set { defaults.set(newValue, forKey: "toby.museSeen") }
    }
    /// Toby peut-il toucher les boutons « Supprimer » ? Non par défaut.
    static var allowDelete: Bool {
        get { defaults.bool(forKey: "toby.allowDelete") }
        set { defaults.set(newValue, forKey: "toby.allowDelete") }
    }

    static var token: String {
        if let data = KeychainStore.load(account: tokenAccount), let value = String(data: data, encoding: .utf8), value.count >= 32 { return value }
        return renewToken()
    }

    @discardableResult static func renewToken() -> String {
        let value = (UUID().uuidString + UUID().uuidString).lowercased()
        KeychainStore.save(Data(value.utf8), account: tokenAccount)
        return value
    }

    /// « exemple.workers.dev/mcp » → « https://exemple.workers.dev »
    static func clean(_ raw: String) -> String {
        var s = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !s.isEmpty else { return "" }
        if !s.lowercased().hasPrefix("http") { s = "https://" + s }
        while s.hasSuffix("/") { s.removeLast() }
        if s.hasSuffix("/mcp") { s.removeLast(4) }
        guard let url = URL(string: s), url.scheme?.lowercased() == "https", url.host != nil else { return "" }
        return s
    }

    static var museMessage: String {
        """
        Crée un connecteur personnalisé nommé « Toby iPhone » pour utiliser les apps de mon iPhone.
        - Serveur MCP : \(relayURL)/mcp
        - Transport : Streamable HTTP
        - Authentification : en-tête Authorization: Bearer <jeton>. Demande-moi le jeton dans ta fenêtre sécurisée, jamais dans la discussion.
        Enregistre ce connecteur pour toutes nos discussions, puis appelle l'outil health et dis-moi si mon iPhone répond.
        Ensuite, utilise de préférence l'outil do : toutes les étapes en un seul appel.
        """
    }

    /// Copie un secret : effacé du presse-papiers après 90 s, et jamais partagé avec tes autres appareils.
    static func copySecret(_ value: String) {
        UIPasteboard.general.setItems([["public.utf8-plain-text": value]],
                                      options: [.localOnly: true, .expirationDate: Date().addingTimeInterval(90)])
    }
}
