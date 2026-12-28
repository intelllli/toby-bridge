import Foundation

/// L'app qui porte réellement Toby : lui-même, ou LiveContainer quand il y est lancé.
///
/// LiveContainer remplace `Bundle.main` par celui de l'app invitée, mais iOS ne connaît que
/// LiveContainer : c'est son identifiant qu'il faut pour revenir au premier plan, ses droits
/// (Bonjour, audio en arrière-plan) qui comptent, et son lien qui ramène ici.
enum TobyHost {
    /// Le paquet de LiveContainer, `nil` quand Toby est installé directement.
    static let container: Bundle? = {
        let type = UserDefaults.self as AnyObject
        let selector = NSSelectorFromString("lcMainBundle")
        guard type.responds(to: selector) else { return nil }
        return type.perform(selector)?.takeUnretainedValue() as? Bundle
    }()

    static var isGuest: Bool { container != nil }

    /// Multitâche de LiveContainer : l'app tourne dans une extension, qui n'a pas le droit de
    /// piloter l'iPhone ni de rester éveillée.
    static let isWindowed: Bool = {
        let selector = NSSelectorFromString("isLiveProcess")
        guard container != nil, let method = class_getClassMethod(UserDefaults.self, selector) else { return false }
        typealias Getter = @convention(c) (AnyClass, Selector) -> Bool
        return unsafeBitCast(method_getImplementation(method), to: Getter.self)(UserDefaults.self, selector)
    }()

    /// L'identifiant sous lequel iOS connaît ce processus.
    static var bundleIdentifier: String? { container?.bundleIdentifier ?? Bundle.main.bundleIdentifier }

    /// Le lien qui ramène à Toby depuis une autre app.
    static var returnScheme: String {
        guard container != nil else { return "loopctrl-app" }
        let selector = NSSelectorFromString("lcAppUrlScheme")
        let type = UserDefaults.self as AnyObject
        guard type.responds(to: selector), let scheme = type.perform(selector)?.takeUnretainedValue() as? String, !scheme.isEmpty else { return "livecontainer" }
        return scheme
    }

    /// Un vieux LiveContainer ne déclare pas l'annonce d'appairage d'iOS 27 ou l'audio en arrière-plan.
    static let isOutdated: Bool = {
        guard let info = container?.infoDictionary else { return false }
        let services = info["NSBonjourServices"] as? [String] ?? []
        let modes = info["UIBackgroundModes"] as? [String] ?? []
        return !services.contains { $0.hasPrefix("_remotepairing-pairable-host._tcp") } || !modes.contains("audio")
    }()
}
