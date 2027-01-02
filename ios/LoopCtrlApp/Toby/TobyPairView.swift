import SwiftUI

/// L'appairage, seul à l'écran : rien d'autre ne tourne pendant ce temps.
struct TobyPairView: View {
    @Environment(\.dismiss) private var dismiss
    @ObservedObject private var pairing = OnDevicePairing.shared
    @State private var picking = false
    @State private var importError: String?
    @State private var copied = false

    var body: some View {
        ScrollView {
            VStack(spacing: 14) {
                W98Window(title: "Appairer cet iPhone") { content }
                if pairing.phase != .paired {
                    W98Window(title: "Ça bloque ?") {
                        text("Copie le journal et envoie-le à Claude : il dit ce que Toby faisait. Il ne contient ni jeton, ni code.")
                        Button(copied ? "Journal copié" : "Copier le journal") {
                            UIPasteboard.general.string = TobyCrash.journal()
                            copied = true
                        }.buttonStyle(W98ButtonStyle())
                    }
                }
                if !pairing.isRunning, pairing.phase != .paired {
                    W98Window(title: "J'ai déjà un fichier d'appairage") {
                        Button("Importer un fichier") { picking = true }.buttonStyle(W98ButtonStyle())
                        if let importError { text(importError, color: W98.bad) }
                    }
                    Button("Fermer") { dismiss() }.buttonStyle(W98ButtonStyle())
                }
            }
            .padding(12)
            .frame(maxWidth: 520)
            .frame(maxWidth: .infinity)
        }
        .background(W98.desktop.ignoresSafeArea())
        .preferredColorScheme(.light)
        .interactiveDismissDisabled(pairing.isRunning)
        .fileImporter(isPresented: $picking, allowedContentTypes: PairingFileStore.supportedContentTypes) { result in
            do {
                try PairingFileStore.importFile(from: result.get())
                dismiss()
            } catch { importError = error.localizedDescription }
        }
    }

    @ViewBuilder private var content: some View {
        switch pairing.phase {
        case .idle:
            if OnDevicePairing.isSupported {
                text("Ton iPhone va donner à Toby la permission de l'utiliser. Ça se fait une seule fois.")
                text("L'iPhone va te demander le réseau local, les notifications et la position : autorise les trois.")
                text("La position sert seulement à empêcher iOS d'endormir Toby pendant que tu es dans Réglages. Toby ne la lit pas et ne l'envoie pas.")
                begin("Commencer l'appairage")
            } else {
                text("Il faut iOS 27 pour appairer l'iPhone sans ordinateur. Avant, importe un fichier d'appairage.")
            }
        case .waiting where pairing.denied:
            text("L'iPhone empêche Toby d'utiliser le réseau local. Autorise « Réseau local » dans les réglages de \(TobyHost.isGuest ? "LiveContainer" : "Toby"), puis reviens.", color: W98.bad)
            Button("Ouvrir les réglages") { UIApplication.shared.open(URL(string: UIApplication.openSettingsURLString)!) }
                .buttonStyle(W98ButtonStyle(bold: true))
            stop
        case .waiting where !pairing.visible:
            text("Toby se prépare… Si l'iPhone demande l'accès au réseau local, touche Autoriser.")
            stop
        case .waiting:
            if let slept = pairing.sleptFor {
                text("iOS avait endormi Toby pendant \(Int(slept)) s. Il est réveillé : ferme Réglages, rouvre-les et touche « \(OnDevicePairing.hostName) ».", color: W98.bad)
            }
            text("Toby est prêt. À toi :", bold: true)
            line("1", "Ouvre Réglages, puis Confidentialité et sécurité, puis Mode développeur.")
            line("2", "Descends et touche « \(OnDevicePairing.hostName) ».")
            line("3", "Le code arrive en notification. Sinon, reviens ici : il sera affiché.")
            stop
        case .showPin(let pin):
            text("Tape ce code dans Réglages :")
            Text(verbatim: pin)
                .font(.system(size: 44, weight: .bold, design: .monospaced))
                .foregroundColor(W98.dark)
                .lineLimit(1)
                .minimumScaleFactor(0.5)
                .frame(maxWidth: .infinity, minHeight: 76)
                .background(Color.white)
                .overlay(Bevel(sunken: true))
                .accessibilityLabel(Text(verbatim: pin.map(String.init).joined(separator: " ")))
            stop
        case .paired:
            text("Cet iPhone est appairé.", bold: true)
            text("Il reste à installer les outils qui permettent à Toby de toucher l'écran.")
            Button("Continuer") { dismiss() }.buttonStyle(W98ButtonStyle(bold: true))
        case .failed(let why):
            text(why, color: W98.bad)
            begin("Recommencer")
        }
    }

    private func begin(_ title: String) -> some View {
        Button(title) { importError = nil; pairing.start() }.buttonStyle(W98ButtonStyle(bold: true))
    }

    private var stop: some View {
        Button("Arrêter") { pairing.stop() }.buttonStyle(W98ButtonStyle())
    }

    private func line(_ number: String, _ value: String) -> some View {
        HStack(alignment: .top, spacing: 8) {
            Text(verbatim: number + ".").font(W98.font(bold: true)).foregroundColor(W98.dark)
            text(value)
        }
    }

    private func text(_ value: String, bold: Bool = false, color: Color = W98.dark) -> some View {
        Text(value).font(W98.font(bold: bold)).foregroundColor(color).fixedSize(horizontal: false, vertical: true)
    }
}
