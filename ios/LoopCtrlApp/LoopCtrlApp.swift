// Modifié pour Toby Bridge (voir NOTICE-TOBY.md).
import SwiftUI

@main
struct LoopCtrlApp: App {
    @StateObject private var appState = AppState()
    /// Clients and log of the runner on this device; shared by Settings and Logs.
    @StateObject private var runnerAdmin = RunnerAdmin()
    /// 远程服务 connections (relay enrolment), shared by the home card and Settings.
    @StateObject private var remote = RemoteServiceStore()
    /// Outcome of a pairing file shared to the app, shown as an alert.
    @State private var sharedPairing: SharedPairingResult?

    struct SharedPairingResult: Identifiable {
        let id = UUID()
        let fileName: String
        let error: String?
    }

    init() {
        // Touch the logger during init so every run produces a file, even one
        // that crashes before the user does anything.
        TobyCrash.install()
        loopctrlLog("App launched")
        SilentAudioKeepAlive.log = { loopctrlLog($0) }
        _ = OnDevicePairing.shared   // écoute les réveils dès le départ
        #if targetEnvironment(simulator)
        if let last = TobyCrash.previous { loopctrlLog("Dernière fermeture : " + last.split(separator: "\n").dropFirst().prefix(14).joined(separator: "\n")) }
        #endif
        if let host = TobyHost.container {
            let version = host.infoDictionary?["CFBundleShortVersionString"] as? String ?? "?"
            loopctrlLog("Host: LiveContainer \(version)\(TobyHost.isWindowed ? ", windowed" : "")\(TobyHost.isOutdated ? ", outdated" : "")")
        }
    }

    var body: some Scene {
        WindowGroup {
            NavigationStack {
                TobyHomeView()
                    .environmentObject(appState)
            }
            .environmentObject(appState)
            .environmentObject(runnerAdmin)
            .environmentObject(remote)
            // The system broadcast's picker, pressed by the home row or by the
            // runner (`system_broadcast`), whatever screen is up.
            .background(BroadcastPickerHost().frame(width: 1, height: 1).opacity(0.01).allowsHitTesting(false))
            .sheet(item: $appState.pendingAuthRequest) { request in
                AuthRequestView(request: request)
                    .environmentObject(appState)
            }
            // A pairing file shared to LoopCtrl from another app (Files, Mail,
            // AirDrop, a chat): validate, store, and say so either way.
            .onOpenURL { url in
                // loopctrl://connect?… (or loopctrl-app://connect?…): a remote
                // service invite. The home screen shows its confirmation.
                if RemoteInvite.isInviteLink(url) {
                    remote.receive(link: url)
                    return
                }
                // loopctrl:// belongs to this app: it is also the runner.
                if url.scheme?.lowercased() == "loopctrl" {
                    InProcessRunner.handle(url)
                    return
                }
                guard url.isFileURL else { return }
                let name = url.lastPathComponent
                do {
                    try PairingFileStore.importShared(from: url)
                    loopctrlLog("Pairing file received via share: \(name)")
                    sharedPairing = SharedPairingResult(fileName: name, error: nil)
                } catch {
                    loopctrlLog("Shared file \(name) rejected: \(error.localizedDescription)")
                    sharedPairing = SharedPairingResult(fileName: name, error: error.localizedDescription)
                }
            }
            .alert(item: $sharedPairing) { result in
                if let error = result.error {
                    return Alert(title: Text(L10n.t(.pairingRejectedTitle)),
                                 message: Text("\(result.fileName)\n\n\(error)"),
                                 dismissButton: .default(Text(L10n.t(.doneButton))))
                }
                return Alert(title: Text(L10n.t(.pairingReceivedTitle)),
                             message: Text(String(format: L10n.t(.pairingReceivedBody), result.fileName)),
                             dismissButton: .default(Text(L10n.t(.doneButton))))
            }
        }
    }
}
