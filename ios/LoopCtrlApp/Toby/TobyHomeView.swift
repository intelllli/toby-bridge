import SwiftUI
import UIKit

/// L'accueil de Toby : quatre étapes à cocher, puis Démarrer.
struct TobyHomeView: View {
    @EnvironmentObject private var appState: AppState
    @EnvironmentObject private var runnerAdmin: RunnerAdmin
    @EnvironmentObject private var remote: RemoteServiceStore
    @StateObject private var runner = RunnerStatus()
    @StateObject private var engineLink = CoreDeviceLink()
    @StateObject private var mounter = DDIMounter()
    @ObservedObject private var link = TobyLink.shared

    @State private var paired = PairingFileStore.exists
    @State private var showPair = false
    @State private var ready = DeveloperDiskImage.status().isMounted
    @State private var showSetup = false
    @State private var showEngine = false
    @State private var showRelay = false
    @State private var relay = TobyConfig.relayURL
    @State private var allowDelete = TobyConfig.allowDelete
    @State private var starting = false
    @State private var startError: String?
    @State private var copied: String?
    @State private var confirmRenew = false
    @State private var probing = false
    @State private var needsTunnel = false
    @State private var crash = TobyCrash.previous

    var body: some View {
        ScrollView {
            VStack(spacing: 14) {
                if let crash { crashWindow(crash) }
                if TobyHost.isWindowed || TobyHost.isOutdated { guestWindow }
                statusWindow
                if !ready || relay.isEmpty || !link.museSeen { setupWindow }
                journalWindow
                optionsWindow
            }
            .padding(12)
            .frame(maxWidth: 520)
            .frame(maxWidth: .infinity)
        }
        .background(W98.desktop.ignoresSafeArea())
        .preferredColorScheme(.light)
        .toolbar(.hidden, for: .navigationBar)
        .onAppear {
            refresh()
            #if targetEnvironment(simulator)
            essai()
            #endif
            watchEngine()
            link.start()
        }
        .onDisappear { runner.stopPolling(); engineLink.stopPolling() }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didBecomeActiveNotification)) { _ in refresh() }
        .onReceive(NotificationCenter.default.publisher(for: Notification.Name("LoopCtrlServiceStartFailed"))) { _ in
            starting = false
            startError = L10n.ui(.runnerStartFailed)
        }
        .onChange(of: ready) { _ in watchEngine() }
        .onChange(of: runner.isRunning) { on in if on { starting = false; startError = nil } }
        .sheet(isPresented: $showPair, onDismiss: refresh) { TobyPairView() }
        .sheet(isPresented: $showSetup, onDismiss: refresh) { DDIMountView() }
        .sheet(isPresented: $showEngine, onDismiss: refresh) {
            OptionsView(runner: runner, link: engineLink)
                .environmentObject(appState)
                .environmentObject(runnerAdmin)
                .environmentObject(remote)
        }
        .sheet(isPresented: $showRelay, onDismiss: { relay = TobyConfig.relayURL }) { TobyRelayView() }
        .confirmationDialog("Changer le jeton ? Muse perdra l'accès jusqu'à ce que tu lui donnes le nouveau.", isPresented: $confirmRenew, titleVisibility: .visible) {
            Button("Changer le jeton", role: .destructive) { TobyConfig.renewToken(); link.restart() }
            Button("Annuler", role: .cancel) {}
        }
    }

    // MARK: - État

    private var headline: String {
        if link.paused { return "Toby est en pause." }
        if starting { return "Toby démarre… Laisse l'app ouverte." }
        if mounter.isRunning { return "Je réinstalle les outils…" }
        if !ready { return "Prépare d'abord cet iPhone." }
        if !runner.isRunning { return "Toby est prêt à démarrer." }
        if relay.isEmpty { return "Il manque le relais." }
        switch link.state {
        case .online: return "Toby est en ligne. Tu peux quitter l'app."
        case .connecting: return "Connexion au relais…"
        default: return "Relais injoignable, je réessaie."
        }
    }

    private var statusWindow: some View {
        W98Window(title: "Toby Bridge") {
            HStack(spacing: 12) {
                Image("toby-face").interpolation(.none).resizable().scaledToFit().frame(width: 64, height: 64)
                    .accessibilityHidden(true)
                Text(headline).font(W98.font()).foregroundColor(W98.dark).fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
            }
            if let startError {
                Text(startError).font(W98.font()).foregroundColor(W98.bad).fixedSize(horizontal: false, vertical: true)
            }
            if needsTunnel, !runner.isRunning {
                Button("Ouvrir \(TunnelApp.selected.displayName)") {
                    TunnelApp.selected.open()
                }.buttonStyle(W98ButtonStyle())
            }
            if runner.isRunning {
                HStack(spacing: 8) {
                    Button(link.paused ? "Reprendre" : "Pause") { link.setPaused(!link.paused) }.buttonStyle(W98ButtonStyle())
                    Button("Arrêter", action: stop).buttonStyle(W98ButtonStyle(bold: true))
                }
            } else {
                Button("Démarrer", action: start).buttonStyle(W98ButtonStyle(bold: true)).disabled(!ready || starting)
            }
        }
    }

    // MARK: - Fermeture brutale

    private func crashWindow(_ report: String) -> some View {
        W98Window(title: "Toby s'est fermé tout seul") {
            Text("Envoie le rapport à Claude : il dit exactement ce qui a cassé. Il ne contient ni jeton ni mot de passe.")
                .font(W98.font()).foregroundColor(W98.dark).fixedSize(horizontal: false, vertical: true)
            Text(verbatim: cause(of: report)).font(W98.font()).foregroundColor(W98.bad).fixedSize(horizontal: false, vertical: true)
            HStack(spacing: 8) {
                Button(copied == "crash" ? "Rapport copié" : "Copier le rapport") {
                    UIPasteboard.general.string = report
                    flash("crash")
                }.buttonStyle(W98ButtonStyle(bold: true))
                Button("Fermer") { TobyCrash.forget(); crash = nil }.buttonStyle(W98ButtonStyle())
            }
        }
    }

    /// La ligne qui résume le rapport : une capture d'écran suffit alors à comprendre.
    private func cause(of report: String) -> String {
        let lines = report.split(separator: "\n").dropFirst()
        let line = lines.first { $0.hasPrefix("FIGÉ") || $0.hasPrefix("FERMÉ") || $0.contains("Exception") } ?? lines.first ?? ""
        return String(line.prefix(160))
    }

    // MARK: - LiveContainer

    private var guestWindow: some View {
        W98Window(title: "LiveContainer") {
            Text(TobyHost.isWindowed
                 ? "Toby est ouvert en fenêtre. Ouvre-le en plein écran : appui long sur Toby dans LiveContainer, puis lance-le sans le multitâche."
                 : "Ton LiveContainer est trop ancien pour l'appairage d'iOS 27. Mets-le à jour, puis rouvre Toby.")
                .font(W98.font()).foregroundColor(W98.dark).fixedSize(horizontal: false, vertical: true)
        }
    }

    // MARK: - Installation

    private var setupWindow: some View {
        W98Window(title: "Installation") {
            step(1, "Appairer cet iPhone", done: ready || paired)
            if !ready, !paired {
                Button("Commencer") { showPair = true }.buttonStyle(W98ButtonStyle(bold: true))
            }
            step(2, "Installer les outils", done: ready)
            if !ready, paired {
                Button("Installer") { showSetup = true }.buttonStyle(W98ButtonStyle()).disabled(mounter.isRunning)
            }
            step(3, "Relier Toby à Internet", done: !relay.isEmpty)
            if relay.isEmpty {
                Button("Configurer le relais") { showRelay = true }.buttonStyle(W98ButtonStyle())
            }
            step(4, "Présenter Toby à Muse", done: link.museSeen)
            if !relay.isEmpty {
                museButtons
                Text("Envoie le message à Muse. Il ouvrira une fenêtre sécurisée : c'est là que tu colles le jeton, jamais dans la discussion.")
                    .font(W98.font()).foregroundColor(W98.dark).fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    private var museButtons: some View {
        VStack(spacing: 8) {
            Button(copied == "message" ? "Message copié" : "Copier le message pour Muse") {
                UIPasteboard.general.string = TobyConfig.museMessage
                flash("message")
            }.buttonStyle(W98ButtonStyle())
            Button(copied == "token" ? "Jeton copié pour 90 secondes" : "Copier le jeton") {
                TobyConfig.copySecret(TobyConfig.token)
                flash("token")
            }.buttonStyle(W98ButtonStyle())
        }
    }

    private func step(_ number: Int, _ title: String, done: Bool) -> some View {
        HStack(spacing: 10) {
            ZStack {
                Rectangle().fill(Color.white)
                Bevel(sunken: true)
                if done { Image(systemName: "checkmark").font(.system(size: 13, weight: .black)).foregroundColor(W98.ok) }
                else { Text(verbatim: "\(number)").font(W98.font()).foregroundColor(W98.dark) }
            }
            .frame(width: 26, height: 26)
            Text(title).font(W98.font(bold: !done)).foregroundColor(W98.dark)
            Spacer(minLength: 0)
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text("\(title), \(done ? "fait" : "à faire")"))
    }

    // MARK: - Journal

    private var journalWindow: some View {
        W98Window(title: "Journal") {
            VStack(alignment: .leading, spacing: 6) {
                if link.journal.isEmpty {
                    Text("Ce que fait Toby s'affichera ici.").font(W98.font()).foregroundColor(W98.shade)
                }
                ForEach(link.journal.prefix(12)) { entry in
                    HStack(alignment: .top, spacing: 8) {
                        Text(entry.date, format: .dateTime.hour().minute()).foregroundColor(W98.shade)
                        Text(verbatim: entry.text).foregroundColor(entry.ok == false ? W98.bad : W98.dark)
                            .fixedSize(horizontal: false, vertical: true)
                        Spacer(minLength: 0)
                        Text(verbatim: entry.ok == nil ? "…" : entry.ok == true ? "OK" : "Refusé ou raté")
                            .foregroundColor(entry.ok == false ? W98.bad : W98.shade)
                    }
                    .font(W98.font())
                }
            }
            .padding(8)
            .frame(maxWidth: .infinity, minHeight: 60, alignment: .topLeading)
            .background(Color.white)
            .overlay(Bevel(sunken: true))
        }
    }

    // MARK: - Options

    private var optionsWindow: some View {
        W98Window(title: "Options") {
            Toggle(isOn: $allowDelete) {
                Text("Laisser Toby toucher les boutons « Supprimer »").font(W98.font()).foregroundColor(W98.dark)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .tint(W98.navy)
            .onChange(of: allowDelete) { TobyConfig.allowDelete = $0 }
            Text("Les banques, les paiements et les mots de passe restent toujours bloqués.")
                .font(W98.font()).foregroundColor(W98.dark).fixedSize(horizontal: false, vertical: true)
            if ready, !relay.isEmpty, link.museSeen { museButtons }
            Button("Relais") { showRelay = true }.buttonStyle(W98ButtonStyle())
            Button("Changer le jeton") { confirmRenew = true }.buttonStyle(W98ButtonStyle())
            Button("Préparation de l'iPhone") { showSetup = true }.buttonStyle(W98ButtonStyle()).disabled(mounter.isRunning)
            Button(copied == "journal" ? "Journal copié" : "Copier le journal") {
                UIPasteboard.general.string = TobyCrash.journal()
                flash("journal")
            }.buttonStyle(W98ButtonStyle())
            Button("Réglages du moteur") { showEngine = true }.buttonStyle(W98ButtonStyle())
            if TobyHost.isGuest {
                Text("Toby tourne dans LiveContainer : si tu y ouvres une autre app, Toby s'arrête.")
                    .font(W98.font()).foregroundColor(W98.dark).fixedSize(horizontal: false, vertical: true)
            }
            Text(verbatim: "Toby \(TobyConfig.version) · moteur LoopCtrl (Apache 2.0)").font(W98.font()).foregroundColor(W98.shade)
        }
    }

    // MARK: - Actions

    private func flash(_ what: String) {
        copied = what
        Task { try? await Task.sleep(nanoseconds: 2_500_000_000); if copied == what { copied = nil } }
    }

    private func start() {
        startError = nil
        needsTunnel = false
        starting = true
        Task { await launch() }
    }

    private func launch() async {
        // Sans tunnel, le moteur démarrerait en mode dégradé, avec un bandeau et un code à taper
        if !InProcessRunner.bootstrapped, OnDevicePairing.isSupported, await LocalDevVPN.probeTunnel() != .reachable {
            starting = false
            needsTunnel = true
            startError = "Le tunnel ne répond pas. Connecte \(TunnelApp.selected.displayName) en Wi-Fi, puis touche Démarrer."
            return
        }
        link.setPaused(false)
        link.start()
        do { try InProcessRunner.start() } catch {
            loopctrlLog("Toby: start failed: \(error.localizedDescription)")
            starting = false
            startError = L10n.ui(.runnerStartFailed)
            return
        }
        Task {
            try? await Task.sleep(nanoseconds: 60_000_000_000)
            if starting { starting = false; startError = "Toby met trop de temps à démarrer. Vérifie que le tunnel est connecté, puis réessaie." }
        }
    }

    #if targetEnvironment(simulator)
    /// Captures automatiques sur le simulateur (Scripts/essai-simulateur.sh).
    private func essai() {
        switch ProcessInfo.processInfo.environment["TOBY_ESSAI"] ?? UserDefaults.standard.string(forKey: "TobyEssai") {
        case "preparation": showSetup = true
        case "appairage": showPair = true; OnDevicePairing.shared.start()
        case "fige": DispatchQueue.main.asyncAfter(deadline: .now() + 2) { Thread.sleep(forTimeInterval: 600) }
        case "port": Task { _ = await LocalDevVPN.probeTunnel() }
        case "relais": showRelay = true
        case "plantage": fatalError("essai")
        default: break
        }
    }
    #endif

    private func stop() {
        link.setPaused(true)
        InProcessRunner.stop()
        Task { try? await Task.sleep(nanoseconds: 1_500_000_000); await runner.check() }
    }

    /// Sans les outils, le moteur ne peut pas tourner : inutile de l'interroger.
    private func watchEngine() {
        if ready { runner.startPolling(); engineLink.startPolling() } else { runner.stopPolling(); engineLink.stopPolling() }
    }

    private func refresh() {
        paired = PairingFileStore.exists
        ready = DeveloperDiskImage.status().isMounted
        // Après un redémarrage tout est encore là sauf les outils : on les remet sans rien demander
        guard !ready, !showSetup, !showPair, !OnDevicePairing.shared.isRunning, !mounter.isRunning, !probing, PairingFileStore.exists, DeveloperDiskImageStore.isComplete,
              NetworkTypeMonitor.shared.current == .wifi else { return }
        probing = true
        Task { @MainActor in
            defer { probing = false }
            guard await LocalDevVPN.probeTunnel() == .reachable, !showSetup, !showPair, !mounter.isRunning else { return }
            await mounter.mount()
            ready = DeveloperDiskImage.status().isMounted
        }
    }
}

/// Coller l'adresse d'un relais existant, ou en créer un depuis l'iPhone.
struct TobyRelayView: View {
    @Environment(\.dismiss) private var dismiss
    @State private var address = TobyConfig.relayURL
    @State private var key = ""
    @State private var progress: String?
    @State private var message: String?
    @State private var failed = false
    @State private var busy = false

    var body: some View {
        ScrollView {
            VStack(spacing: 14) {
                W98Window(title: "J'ai déjà un relais") {
                    text("Si Toby tourne déjà sur ton PC ou ton Mac, colle la même adresse. Chaque appareil garde son propre jeton.")
                    field("https://….workers.dev", text: $address, secure: false)
                    Button("Tester et enregistrer") { Task { await save() } }
                        .buttonStyle(W98ButtonStyle(bold: true)).disabled(busy || TobyConfig.clean(address).isEmpty)
                }
                W98Window(title: "Créer mon relais") {
                    text("Gratuit, avec un compte Cloudflare. Obtiens une clé, colle-la ici : Toby s'en sert une fois et ne la garde pas.")
                    Button("Obtenir ma clé") { UIApplication.shared.open(TobyCloudflare.keyURL) }.buttonStyle(W98ButtonStyle())
                    field("Clé Cloudflare", text: $key, secure: true)
                    Button("Créer") { Task { await create() } }
                        .buttonStyle(W98ButtonStyle(bold: true)).disabled(busy || key.isEmpty)
                }
                if let line = progress ?? message {
                    W98Window(title: "Relais") { text(line, color: failed ? W98.bad : W98.dark) }
                }
                Button("Fermer") { dismiss() }.buttonStyle(W98ButtonStyle()).disabled(busy)
            }
            .padding(12)
            .frame(maxWidth: 520)
            .frame(maxWidth: .infinity)
        }
        .background(W98.desktop.ignoresSafeArea())
        .preferredColorScheme(.light)
        .interactiveDismissDisabled(busy)
    }

    private func text(_ value: String, color: Color = W98.dark) -> some View {
        Text(value).font(W98.font()).foregroundColor(color).fixedSize(horizontal: false, vertical: true)
    }

    @ViewBuilder private func field(_ placeholder: String, text: Binding<String>, secure: Bool) -> some View {
        Group {
            if secure { SecureField(placeholder, text: text) } else { TextField(placeholder, text: text).keyboardType(.URL) }
        }
        .font(.system(size: 16))
        .foregroundColor(.black)
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
        .padding(.horizontal, 8)
        .frame(minHeight: 44)
        .background(Color.white)
        .overlay(Bevel(sunken: true))
    }

    private func save() async {
        busy = true; failed = false; message = nil
        progress = "J'essaie de joindre le relais…"
        defer { busy = false; progress = nil }
        let clean = TobyConfig.clean(address)
        guard let url = URL(string: clean + "/"),
              let (data, _) = try? await URLSession.shared.data(from: url),
              let info = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any], info["v"] as? Int == 3 else {
            failed = true
            message = "Pas de relais Toby à cette adresse. Vérifie-la, ou mets à jour le relais depuis l'app de ton ordinateur."
            return
        }
        finish(clean)
    }

    private func create() async {
        busy = true; failed = false; message = nil
        defer { busy = false; progress = nil; key = "" }
        do { finish(try await TobyCloudflare.create(key: key) { progress = $0 + "…" }) }
        catch { failed = true; message = error.localizedDescription }
    }

    private func finish(_ url: String) {
        TobyConfig.relayURL = url
        TobyLink.shared.restart()
        dismiss()
    }
}
