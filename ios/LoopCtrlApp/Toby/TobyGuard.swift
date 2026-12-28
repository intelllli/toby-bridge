import Foundation

/// Garde-fous de Toby sur l'iPhone. Ils attrapent les accidents ; ce n'est pas un bac à sable.
enum TobyGuard {
    /// Banques, paiements, mots de passe : Toby n'y touche jamais.
    private static let blockedApps = [
        "bank", "banq", "boursorama", "bourso", "bnpparibas", "hellobank", "creditagricole", "credit-agricole", "creditmutuel",
        "societegenerale", "societe-generale", "caisse", "labanquepostale", "lcl", "cic.", "fortuneo", "monabanq", "revolut", "n26",
        "paypal", "lydia", "sumeria", "wise", "transferwise", "qonto", "edenred", "swile", "wallet", "passbook", "coinbase", "binance",
        "traderepublic", "1password", "onepassword", "bitwarden", "dashlane", "lastpass", "proton.pass", "authenticator", "com.apple.passwords",
    ]
    private static let pay = [
        "payer", "paiement", "acheter", "achat", "commander", "passer la commande", "apple pay", "virement", "envoyer de l argent",
        "s abonner", "faire un don", "pay", "buy", "purchase", "checkout", "place order", "subscribe", "send money", "transfer money", "donate",
    ]
    private static let erase = [
        "supprimer", "effacer", "desinstaller", "reinitialiser", "vider la corbeille", "delete", "erase", "uninstall", "reset", "remove app",
    ]
    private static let secrets = ["mot de passe", "password", "passcode", "code pin", "code secret", "cryptogramme", "cvv", "cvc", "numero de carte", "card number"]

    static func normalize(_ s: String) -> String {
        let folded = s.folding(options: [.diacriticInsensitive, .caseInsensitive], locale: Locale(identifier: "fr_FR"))
        let mapped = folded.unicodeScalars.map { CharacterSet.alphanumerics.contains($0) ? Character($0) : " " }
        return String(mapped).split(separator: " ").joined(separator: " ")
    }
    private static func has(_ text: String, _ words: [String]) -> Bool {
        let padded = " " + normalize(text) + " "
        return words.contains { padded.contains(" " + $0 + " ") }
    }

    static func blocksApp(_ id: String) -> Bool {
        let s = id.lowercased(), plain = normalize(id).replacingOccurrences(of: " ", with: "")
        return blockedApps.contains { s.contains($0) || plain.contains($0) }
    }
    static func isSecretField(_ label: String) -> Bool { has(label, secrets) }

    /// Raison du refus, ou nil si le bouton est libre.
    static func refusal(forButton label: String) -> String? {
        if has(label, pay) { return "« \(label.prefix(40)) » engage de l'argent : c'est à l'utilisateur de le toucher lui-même." }
        if !TobyConfig.allowDelete, has(label, erase) { return "« \(label.prefix(40)) » efface quelque chose : l'utilisateur doit le toucher lui-même, ou l'autoriser dans Toby." }
        return nil
    }
}
