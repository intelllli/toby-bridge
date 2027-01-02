import XCTest

/// Un doigt qui fait tout l'appairage, autorisations comprises. Le faux iPhone est lancé par
/// Scripts/essai-appairage.sh ; ils se donnent le départ par des fichiers dans TOBY_RELAIS.
final class Appairage: XCTestCase {
    private let env = ProcessInfo.processInfo.environment
    private lazy var toby = XCUIApplication(bundleIdentifier: env["TOBY_APP"] ?? "com.intelli.toby")
    private let maison = XCUIApplication(bundleIdentifier: "com.apple.springboard")
    private let reglages = XCUIApplication(bundleIdentifier: "com.apple.Preferences")
    private var relais: String { env["TOBY_RELAIS"] ?? NSTemporaryDirectory() }

    private func photo(_ nom: String) {
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(relais)/\(env["TOBY_NOM"] ?? "toby")-\(nom).png"))
    }
    private func signale(_ nom: String) { FileManager.default.createFile(atPath: "\(relais)/\(nom)", contents: Data()) }
    private func attendsFichier(_ nom: String, _ secondes: TimeInterval) -> Bool {
        let fin = Date().addingTimeInterval(secondes)
        while Date() < fin { if FileManager.default.fileExists(atPath: "\(relais)/\(nom)") { return true }; usleep(300_000) }
        return false
    }
    private func autorise() {
        for nom in ["Allow While Using App", "Autoriser lorsque l’app est active", "Autoriser", "Allow", "OK"] where maison.buttons[nom].exists { photo("demande"); maison.buttons[nom].tap(); return }
    }
    /// Attend un texte, en acceptant ce que l'iPhone demande entre-temps.
    private func attends(_ texte: String, _ secondes: TimeInterval = 40) -> Bool {
        let fin = Date().addingTimeInterval(secondes)
        while Date() < fin {
            if toby.staticTexts[texte].exists { autorise(); return true }
            autorise()
            usleep(400_000)
        }
        photo("attente-vaine")
        return false
    }
    private func touche(_ nom: String) {
        let bouton = toby.buttons[nom].firstMatch
        XCTAssertTrue(bouton.waitForExistence(timeout: 30), "bouton « \(nom) »")
        if !bouton.isHittable { toby.swipeUp() }
        bouton.tap()
    }

    func testAppairage() {
        continueAfterFailure = false
        toby.launchArguments = (env["TOBY_ARGS"] ?? "").split(separator: " ").map(String.init) + ["-AppleLanguages", "(fr)", "-AppleLocale", "fr_FR"]
        toby.launch()
        XCTAssertTrue(toby.buttons["Commencer"].waitForExistence(timeout: 90), "accueil")
        photo("1-accueil")
        touche("Commencer")
        touche("Commencer l'appairage")
        XCTAssertTrue(attends("Toby est prêt. À toi :"), "annoncé")
        for _ in 0..<8 { autorise(); sleep(1) }   // les demandes suivantes
        photo("2-pret")

        // Insister : arrêter et recommencer plusieurs fois de suite
        for _ in 0..<5 { touche("Arrêter"); touche("Commencer l'appairage") }
        XCTAssertTrue(attends("Toby est prêt. À toi :"), "annoncé après insistance")

        // Dans Réglages, une première tentative qui raccroche, puis la bonne
        reglages.activate()
        XCTAssertTrue(reglages.wait(for: .runningForeground, timeout: 20))
        sleep(20)
        signale("1-coupe")
        XCTAssertTrue(attendsFichier("1-fait", 60), "premier contact")
        // iOS endort Toby : il doit se réveiller, se réannoncer, et l'appairage marcher quand même
        signale("1b-endors")
        XCTAssertTrue(attendsFichier("1b-fait", 60), "sommeil")
        sleep(6)
        signale("2-appaire")
        XCTAssertTrue(attendsFichier("2-connecte", 60), "second contact")
        sleep(3)
        photo("3-reglages")
        toby.activate()
        XCTAssertTrue(attends("Tape ce code dans Réglages :"), "code affiché")
        photo("4-code")
        signale("3-tape")
        XCTAssertTrue(attends("Cet iPhone est appairé.", 60), "appairé")
        photo("5-appaire")
        touche("Continuer")
        XCTAssertTrue(toby.buttons["Installer"].waitForExistence(timeout: 20), "étape suivante")
        photo("6-suite")
        XCTAssertEqual(toby.state, .runningForeground)
    }
}
