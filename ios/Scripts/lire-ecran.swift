import Foundation
import Vision
// Écrit le texte visible d'une capture, du haut vers le bas.
let url = URL(fileURLWithPath: CommandLine.arguments[1])
let request = VNRecognizeTextRequest()
request.recognitionLanguages = ["fr-FR", "en-US"]
try VNImageRequestHandler(url: url).perform([request])
let lines = (request.results ?? []).sorted { $0.boundingBox.maxY > $1.boundingBox.maxY }.compactMap { $0.topCandidates(1).first?.string }
print("    [\(url.deletingPathExtension().lastPathComponent)] " + (lines.isEmpty ? "(aucun texte)" : lines.joined(separator: " | ")))
