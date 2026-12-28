#!/bin/bash
# Lance Toby sur le simulateur comme SideStore l'installe (identifiant modifié à la signature)
# et vérifie que l'appairage, le port changeant et le rapport de fermeture tiennent.
# Usage : Scripts/essai-simulateur.sh DOSSIER_CAPTURES (SEUL_LIVECONTAINER=1 pour cette partie seulement)
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; OUT="$1"; mkdir -p "$OUT"; cd "$ROOT"
ID="com.intelli.toby.ABCDE12345"; RATES=0
# macOS n'a pas « timeout » : simctl peut rester bloqué
borne() { perl -e 'alarm shift; exec @ARGV' "$@"; }
dit() { echo "=== [$SECONDS s] $*"; }
# attends SECONDES COMMANDE… : réussit dès que la commande réussit
attends() { local fin=$((SECONDS + $1)); shift; until "$@" > /dev/null 2>&1; do [ $SECONDS -lt $fin ] || return 1; sleep 1; done; }
verdict() { if [ "$2" = 0 ]; then echo "OK    $1"; else echo "RATÉ  $1"; RATES=$((RATES + 1)); fi; }

xcodebuild build -project LoopCtrl.xcodeproj -scheme LoopCtrl -derivedDataPath build-sim \
    -destination 'generic/platform=iOS Simulator' ARCHS=arm64 CODE_SIGNING_ALLOWED=NO ENABLE_DEBUG_DYLIB=NO > "$OUT/build-sim.log" 2>&1 \
    || { grep -E "error:" "$OUT/build-sim.log" | sort -u | head -30; exit 1; }
APP="$ROOT/build-sim/Build/Products/Debug-iphonesimulator/LoopCtrl.app"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $ID" "$APP/Info.plist"
/usr/libexec/PlistBuddy -c "Print :BGTaskSchedulerPermittedIdentifiers" "$APP/Info.plist"
codesign --force --deep --sign - "$APP" 2>/dev/null

export LIRE="$(mktemp -d)/lire"; swiftc -suppress-warnings Scripts/lire-ecran.swift -o "$LIRE" || LIRE=true

# Certaines machines ont un iOS réservé à un modèle : on prend un couple que le simulateur accepte
read -r TYPE RUNTIME <<< "$(xcrun simctl list runtimes -j | python3 -c '
import json, sys
best = None
for r in json.load(sys.stdin)["runtimes"]:
    if not r.get("isAvailable") or not r["version"].startswith("27"): continue
    phones = [t["identifier"] for t in r.get("supportedDeviceTypes", []) if t.get("productFamily") == "iPhone"]
    if phones: best = (phones[len(phones) // 2], r["identifier"])
print(*(best or ("", "")))')"
dit "Simulateur $TYPE, $RUNTIME"
SIM="$(xcrun simctl create Toby "$TYPE" "$RUNTIME")" || exit 1
borne 60 xcrun simctl boot "$SIM"; borne 240 xcrun simctl bootstatus "$SIM" > /dev/null

vivant() { borne 20 xcrun simctl spawn "$SIM" launchctl list | grep "$1" > /dev/null; }
lance() { borne 15 xcrun simctl terminate "$SIM" "$ID" 2>/dev/null; borne 40 xcrun simctl launch "$SIM" "$ID" -AppleLanguages "(fr)" -AppleLocale fr_FR "$@" > /dev/null; }
photo() { borne 20 xcrun simctl io "$SIM" screenshot --type=png "$OUT/$1.png" > "$OUT/photo.txt" 2>&1 || borne 20 xcrun simctl io "$SIM" screenshot --type=png --display=1 "$OUT/$1.png" > "$OUT/photo.txt" 2>&1 || tail -2 "$OUT/photo.txt"; "$LIRE" "$OUT/$1.png"; sips -Z 1100 "$OUT/$1.png" > /dev/null 2>&1; }
journaux() { borne 20 cat "$(xcrun simctl get_app_container "$SIM" "$ID" data)"/Library/Logs/LoopCtrl/*.log; }

dit "L'ancien code ferme-t-il l'app ?"
TMP="$(mktemp -d)"; mkdir "$TMP/Ancien.app"
cat > "$TMP/Ancien.swift" <<'SWIFT'
import SwiftUI
import BackgroundTasks
func dit(_ s: String) { FileHandle.standardError.write(Data((s + "\n").utf8)) }
@main struct Ancien: App {
  init() {
    let id = Bundle.main.bundleIdentifier! + ".pairing"
    dit("ANCIEN register \(BGTaskScheduler.shared.register(forTaskWithIdentifier: id, using: .main) { _ in })")
    DispatchQueue.main.asyncAfter(deadline: .now() + 3) {
      do { try BGTaskScheduler.shared.submit(BGContinuedProcessingTaskRequest(identifier: id, title: "a", subtitle: "b")); dit("ANCIEN submit ok") } catch { dit("ANCIEN submit \(error)") }
    }
  }
  var body: some Scene { WindowGroup { Text("Ancien") } }
}
SWIFT
xcrun -sdk iphonesimulator swiftc -suppress-warnings -target arm64-apple-ios27.0-simulator -parse-as-library -Xlinker -headerpad -Xlinker 0x1000 -module-name Ancien "$TMP/Ancien.swift" -o "$TMP/Ancien.app/Ancien"
cat > "$TMP/Ancien.app/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>com.intelli.ancien.ABCDE12345</string><key>CFBundleExecutable</key><string>Ancien</string><key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>1</string><key>CFBundleVersion</key><string>1</string><key>UILaunchScreen</key><dict/><key>UIApplicationSceneManifest</key><dict><key>UIApplicationSupportsMultipleScenes</key><false/></dict><key>MinimumOSVersion</key><string>27.0</string>
<key>BGTaskSchedulerPermittedIdentifiers</key><array><string>com.intelli.ancien.pairing</string></array></dict></plist>
PLIST
codesign --force --sign - "$TMP/Ancien.app" 2>/dev/null; xcrun simctl install "$SIM" "$TMP/Ancien.app"
xcrun simctl launch --console-pty "$SIM" com.intelli.ancien.ABCDE12345 > "$OUT/ancien.txt" 2>&1 & ANCIEN=$!
if attends 90 grep "ANCIEN register" "$OUT/ancien.txt"; then
    sleep 6; grep -E "ANCIEN|reason|Terminating" "$OUT/ancien.txt" | cut -c1-300 | head -6
    if vivant com.intelli.ancien; then echo "(l'ancien code survit sur le simulateur)"; else echo "(l'ancien code FERME l'app)"; fi
else echo "(ancien code : jamais démarré, essai non concluant)"; tail -3 "$OUT/ancien.txt"; fi
kill $ANCIEN 2>/dev/null; xcrun simctl uninstall "$SIM" com.intelli.ancien.ABCDE12345

xcrun simctl install "$SIM" "$APP"
if [ -z "${SEUL_LIVECONTAINER:-}" ]; then
dit "Écrans"
lance; attends 90 eval 'journaux | grep "App launched"'; sleep 4; photo 1-accueil; vivant "$ID"; verdict "accueil" $?
lance -TobyEssai preparation; sleep 5; photo 2-preparation
lance -TobyEssai relais; sleep 5; photo 3-relais

dit "Appairage"
lance -TobyEssai appairage; attends 60 eval 'journaux | grep "Pairing: published"'; sleep 2; photo 4-appairage; vivant "$ID"; verdict "appairage lancé" $?
borne 30 xcrun simctl launch "$SIM" com.apple.Preferences > /dev/null; sleep 40; photo 7-reglages
vivant "$ID"; verdict "toujours là après 40 s dans Réglages" $?
journaux | grep -i "pairing" | tail -8
journaux | grep "Pairing: published" > /dev/null; verdict "Toby s'annonce à Réglages" $?

dit "Port changeant"
sudo -n ifconfig lo0 alias 10.7.0.1 255.255.255.255
python3 - <<'PY' & FAUX=$!
import socket, threading
def sert(port):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('10.7.0.1', port)); s.listen(50)
    while True:
        c, _ = s.accept(); threading.Thread(target=lambda c=c: (c.recv(4096), c.sendall(b'RPPairing\x00\x02{}'), c.close()), daemon=True).start()
sert(61234)
PY
sleep 1; lance -TobyEssai port; attends 60 eval 'journaux | grep "10.7.0.1:61234 → reachable"'
journaux | grep "Tunnel probe" | tail -2
journaux | grep "10.7.0.1:61234 → reachable" > /dev/null; verdict "port 61234 trouvé sans annonce" $?
kill $FAUX

dit "Rapport de fermeture"
lance -TobyEssai plantage; sleep 5; lance; sleep 6; photo 5-rapport
head -c 300 "$(xcrun simctl get_app_container "$SIM" "$ID" data)/Library/toby-crash.txt"
vivant "$ID"; verdict "redémarre après une fermeture brutale" $?
ls -t ~/Library/Logs/DiagnosticReports/LoopCtrl*.ips 2>/dev/null | head -3

fi
dit "Dans LiveContainer"
Scripts/essai-livecontainer.sh "$SIM" "$OUT" "$APP" "$TMP/Ancien.app"; RATES=$((RATES + $?))
borne 30 xcrun simctl shutdown "$SIM"
dit "$RATES raté(s)"; exit "$RATES"
