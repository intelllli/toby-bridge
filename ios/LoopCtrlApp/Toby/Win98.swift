import SwiftUI

/// Le look Windows 98 : palette, biseaux, police pixel.
enum W98 {
    static let desktop = Color(red: 0, green: 0.502, blue: 0.502)
    static let face = Color(red: 0.753, green: 0.753, blue: 0.753)
    static let light = Color.white
    static let shade = Color(red: 0.502, green: 0.502, blue: 0.502)
    static let dark = Color.black
    static let navy = Color(red: 0, green: 0, blue: 0.502)
    static let sky = Color(red: 0.063, green: 0.518, blue: 0.816)
    static let ok = Color(red: 0, green: 0.42, blue: 0)
    static let bad = Color(red: 0.65, green: 0, blue: 0)

    /// La police est dessinée sur une grille de 11 px : on reste sur ses multiples.
    static func font(_ size: CGFloat = 16.5, bold: Bool = false) -> Font {
        .custom(bold ? "TobySans98-Bold" : "TobySans98-Regular", size: size, relativeTo: .body)
    }
}

/// Bord en relief (bouton) ou en creux (champ).
struct Bevel: View {
    var sunken = false
    var body: some View {
        GeometryReader { g in
            let w = g.size.width, h = g.size.height
            edge(w, h, inset: 0, topLeft: sunken ? W98.shade : W98.light, bottomRight: sunken ? W98.light : W98.dark)
            edge(w, h, inset: 1, topLeft: sunken ? W98.dark : W98.face, bottomRight: sunken ? W98.face : W98.shade)
        }
        .allowsHitTesting(false)
    }
    private func edge(_ w: CGFloat, _ h: CGFloat, inset i: CGFloat, topLeft: Color, bottomRight: Color) -> some View {
        ZStack(alignment: .topLeading) {
            Path { p in
                p.addRect(CGRect(x: i, y: i, width: max(0, w - 2 * i), height: 1))
                p.addRect(CGRect(x: i, y: i, width: 1, height: max(0, h - 2 * i)))
            }.fill(topLeft)
            Path { p in
                p.addRect(CGRect(x: i, y: h - i - 1, width: max(0, w - 2 * i), height: 1))
                p.addRect(CGRect(x: w - i - 1, y: i, width: 1, height: max(0, h - 2 * i)))
            }.fill(bottomRight)
        }
    }
}

struct W98ButtonStyle: ButtonStyle {
    var bold = false
    @Environment(\.isEnabled) private var enabled
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(W98.font(bold: bold))
            .foregroundColor(enabled ? W98.dark : W98.shade)
            .multilineTextAlignment(.center)
            .padding(.horizontal, 12)
            .frame(maxWidth: .infinity, minHeight: 44)
            .offset(x: configuration.isPressed ? 1 : 0, y: configuration.isPressed ? 1 : 0)
            .background(W98.face)
            .overlay(Bevel(sunken: configuration.isPressed))
            .contentShape(Rectangle())
    }
}

/// Une fenêtre : barre de titre bleue et corps gris.
struct W98Window<Content: View>: View {
    let title: String
    @ViewBuilder var content: Content
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(verbatim: title)
                .font(W98.font(bold: true))
                .foregroundColor(.white)
                .lineLimit(1)
                .padding(.horizontal, 6)
                .frame(maxWidth: .infinity, minHeight: 28, alignment: .leading)
                .background(LinearGradient(colors: [W98.navy, W98.sky], startPoint: .leading, endPoint: .trailing))
                .accessibilityAddTraits(.isHeader)
            VStack(alignment: .leading, spacing: 10) { content }
                .padding(10)
        }
        .padding(3)
        .background(W98.face)
        .overlay(Bevel())
    }
}
