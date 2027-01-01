#!/bin/bash
# Lance Toby dans le vrai LiveContainer, sur le simulateur. Appelé par essai-simulateur.sh.
# Usage : Scripts/essai-livecontainer.sh SIMULATEUR DOSSIER_CAPTURES TOBY.app FAUX_IPHONE XCTESTRUN
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; SIM="$1"; OUT="$2"; TOBY="$3"; FAUX_IPHONE="$4"; PLAN="$5"; RATES=0
VERSION=527ea7ec64b4a2ac9de4016cc7d20969a32e81f1; LC=com.kdt.livecontainer
borne() { perl -e 'alarm shift; exec @ARGV' "$@"; }
# attends SECONDES COMMANDE… : réussit dès que la commande réussit
attends() { local fin=$((SECONDS + $1)); shift; until "$@" > /dev/null 2>&1; do [ $SECONDS -lt $fin ] || return 1; sleep 1; done; }
verdict() { if [ "$2" = 0 ]; then echo "OK    $1"; else echo "RATÉ  $1"; RATES=$((RATES + 1)); fi; }

SRC="$(mktemp -d)"; cd "$SRC"
git init -q . && git remote add origin https://github.com/LiveContainer/LiveContainer
git fetch -q --depth 1 origin $VERSION && git checkout -q FETCH_HEAD && git submodule -q update --init --recursive --depth 1
echo "LiveContainer $(git rev-parse --short HEAD)"
# Sur le simulateur, rien n'est signé : on lui donne une équipe fictive, sans quoi il plante au démarrage
perl -0pi -e 's/static NSString\* ans = nil;/static NSString* ans = \@"ABCDE12345";/' LiveContainer/LCSharedUtils.m; grep -c ABCDE12345 LiveContainer/LCSharedUtils.m
xcodebuild build -project LiveContainer.xcodeproj -scheme LiveContainer -configuration Release -derivedDataPath dd \
    -destination 'generic/platform=iOS Simulator' ARCHS=arm64 CODE_SIGNING_ALLOWED=NO ENABLE_DEBUG_DYLIB=NO > "$OUT/build-lc.log" 2>&1 \
    || { grep -E "error:" "$OUT/build-lc.log" | sort -u | head -20; tail -5 "$OUT/build-lc.log"; echo "RATÉ  LiveContainer ne compile pas"; exit 1; }
HOST="$(find dd/Build/Products -maxdepth 2 -name LiveContainer.app | head -1)"
codesign --force --deep --sign - "$HOST" 2>/dev/null
xcrun simctl install "$SIM" "$HOST"; LC="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$HOST/Info.plist")"
DOCS="$(xcrun simctl get_app_container "$SIM" "$LC" data)/Documents"
/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$HOST/Info.plist"

# installe APP NOM CONTENEUR
installe() {
    local app="$DOCS/Applications/$2.app"
    mkdir -p "$DOCS/Applications" "$DOCS/Tweaks" "$DOCS/Data/Application/$3"; rm -rf "$app"; cp -R "$1" "$app"
    /usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $2" "$app/Info.plist"
    python3 "$ROOT/Scripts/macho-livecontainer.py" "$app/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$app/Info.plist")" || return 1
    cat > "$app/LCAppInfo.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict>
<key>LCPatchRevision</key><integer>7</integer><key>LCDataUUID</key><string>$3</string>
<key>LCContainers</key><array><dict><key>folderName</key><string>$3</string><key>name</key><string>$3</string><key>keychainGroupId</key><integer>0</integer></dict></array></dict></plist>
PLIST
    codesign --force --deep --sign - "$app" 2>/dev/null
}
# ouvre NOM CONTENEUR ESSAI
ouvre() {
    borne 15 xcrun simctl terminate "$SIM" "$LC" 2>/dev/null
    export SIMCTL_CHILD_TOBY_ESSAI="${3:-}"
    borne 240 xcrun simctl launch --console-pty "$SIM" "$LC" -selected "$1.app" -selectedContainer "$2" -AppleLanguages "(fr)" -AppleLocale fr_FR > "$OUT/lc-$1.txt" 2>&1 &
}
vivant() { borne 20 xcrun simctl spawn "$SIM" launchctl list | grep "$LC" > /dev/null; }
photo() { borne 20 xcrun simctl io "$SIM" screenshot --type=png "$OUT/$1.png" > "$OUT/photo.txt" 2>&1 || borne 20 xcrun simctl io "$SIM" screenshot --type=png --display=1 "$OUT/$1.png" > "$OUT/photo.txt" 2>&1 || tail -2 "$OUT/photo.txt"; "$LIRE" "$OUT/$1.png"; sips -Z 1100 "$OUT/$1.png" > /dev/null 2>&1; }

BOITE=22222222-2222-4222-8222-222222222222
installe "$TOBY" com.intelli.toby "$BOITE"; verdict "Toby préparé pour LiveContainer" $?
journaux() { cat "$DOCS/Data/Application/$BOITE"/Library/Logs/LoopCtrl/*.log; }
ouvre com.intelli.toby "$BOITE"; attends 90 eval 'journaux | grep "Host: LiveContainer"'; sleep 4; photo 8-lc-accueil; vivant; verdict "LiveContainer : Toby s'ouvre" $?
journaux | grep "Host: LiveContainer" | tail -1; journaux | grep "Host: LiveContainer" > /dev/null; verdict "LiveContainer : reconnu" $?
grep -aE "error|Error|LCBootstrap|exception|reason" "$OUT/lc-com.intelli.toby.txt" | grep -v "LLVM Profile" | sed "s#/Users/[^ ]*/Documents/#…/#g" | cut -c1-700 | head -5
borne 15 xcrun simctl terminate "$SIM" "$LC" 2>/dev/null
"$ROOT"/Scripts/essai-appairage.sh "$SIM" "$OUT" lc "$LC" "echo '$DOCS/Data/Application/$BOITE'" "$FAUX_IPHONE" "$PLAN" -selected com.intelli.toby.app -selectedContainer "$BOITE"; verdict "LiveContainer : appairage complet" $?
exit "$RATES"
