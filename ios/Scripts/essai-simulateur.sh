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

# La même version optimisée que celle qui est livrée, avec le test qui la touche au doigt
xcodebuild build-for-testing -project LoopCtrl.xcodeproj -scheme TobyEssai -configuration Release -derivedDataPath build-sim \
    -destination 'generic/platform=iOS Simulator' ARCHS=arm64 ONLY_ACTIVE_ARCH=NO CODE_SIGN_IDENTITY=- DEVELOPMENT_TEAM= > "$OUT/build-sim.log" 2>&1 \
    || { grep -E "error:" "$OUT/build-sim.log" | sort -u | head -30; tail -5 "$OUT/build-sim.log"; exit 1; }
PLAN="$(ls "$ROOT"/build-sim/Build/Products/*.xctestrun | head -1)"
FAUX_IPHONE="$(Scripts/faux-iphone.sh "$ROOT/build/idevice-src" "$ROOT/build/faux-iphone" 2> "$OUT/faux-iphone.log")" || { tail -20 "$OUT/faux-iphone.log"; exit 1; }
APP="$(mktemp -d)/LoopCtrl.app"; cp -R "$ROOT/build-sim/Build/Products/Release-iphonesimulator/LoopCtrl.app" "$APP"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $ID" "$APP/Info.plist"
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

xcrun simctl install "$SIM" "$APP"
if [ -z "${SEUL_LIVECONTAINER:-}" ]; then
dit "Tout l'appairage, au doigt"
Scripts/essai-appairage.sh "$SIM" "$OUT" app com.intelli.toby "xcrun simctl get_app_container $SIM com.intelli.toby data" "$FAUX_IPHONE" "$PLAN"; verdict "appairage complet" $?
xcrun simctl uninstall "$SIM" com.intelli.toby
dit "Écrans"
lance; attends 90 eval 'journaux | grep "App launched"'; sleep 4; photo 1-accueil; vivant "$ID"; verdict "accueil" $?
lance -TobyEssai preparation; sleep 5; photo 2-preparation
lance -TobyEssai relais; sleep 5; photo 3-relais

dit "Attente dans Réglages"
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
lance -TobyEssai plantage; attends 20 eval '! vivant "$ID"'; vivant "$ID" && echo "RATÉ  le plantage voulu n'a pas eu lieu"
head -12 "$(xcrun simctl get_app_container "$SIM" "$ID" data)/Library/toby-crash.txt"; grep -q "^S" "$(xcrun simctl get_app_container "$SIM" "$ID" data)/Library/toby-crash.txt"; verdict "cause du plantage notée" $?
lance; sleep 6; photo 5-rapport
vivant "$ID"; verdict "redémarre après une fermeture brutale" $?
tue() { kill -9 "$(borne 20 xcrun simctl spawn "$SIM" launchctl list | grep "$ID" | awk '{print $1}' | head -1)"; sleep 2; }
lance -TobyEssai fige; sleep 12; tue; lance; sleep 4; journaux | grep -A12 "Dernière fermeture : FIGÉ" | tail -13; photo 6-fige
journaux | grep "Dernière fermeture : FIGÉ" > /dev/null; verdict "app figée puis fermée : reconnue" $?
lance -TobyEssai appairage; sleep 10; tue; lance; sleep 4
journaux | grep "Dernière fermeture : FERMÉ PENDANT" | tail -1; journaux | grep "Dernière fermeture : FERMÉ PENDANT" > /dev/null; verdict "app fermée pendant l'appairage : reconnue" $?
ls -t ~/Library/Logs/DiagnosticReports/LoopCtrl*.ips 2>/dev/null | head -3

fi
dit "Dans LiveContainer"
Scripts/essai-livecontainer.sh "$SIM" "$OUT" "$APP" "$FAUX_IPHONE" "$PLAN"; RATES=$((RATES + $?))
borne 30 xcrun simctl shutdown "$SIM"
dit "$RATES raté(s)"; exit "$RATES"
