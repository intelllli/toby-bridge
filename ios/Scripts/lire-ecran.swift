import Foundation
import Vision
// Écrit le texte visible d'une capture, du haut vers le bas.
let url = URL(fileURLWithPath: CommandLine.arguments[1])
let name = url.deletingPathExtension().lastPathComponent
let size = (try? Data(contentsOf: url).count) ?? 0
for level in [VNRequestTextRecognitionLevel.accurate, .fast] {
    let request = VNRecognizeTextRequest()
    request.recognitionLevel = level
    request.usesCPUOnly = true
    if level == .accurate { request.recognitionLanguages = ["fr-FR", "en-US"] }
    guard (try? VNImageRequestHandler(url: url).perform([request])) != nil else { continue }
    let lines = (request.results ?? []).sorted { $0.boundingBox.maxY > $1.boundingBox.maxY }.compactMap { $0.topCandidates(1).first?.string }
    print("    [\(name)] " + (lines.isEmpty ? "(aucun texte)" : lines.joined(separator: " | ")))
    exit(0)
}
print("    [\(name)] illisible, \(size) octets")
