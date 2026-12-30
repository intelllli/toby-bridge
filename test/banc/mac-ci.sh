#!/usr/bin/env bash
# Machine d'essai jetable uniquement : clavier français et accès Accessibilité pour les processus de cet essai. Refuse de tourner ailleurs.
[ -n "$CI" ] || { echo "Réservé à la machine d'essai. Sur ton Mac : Réglages Système > Confidentialité et sécurité > Accessibilité."; exit 1; }
cd "$(dirname "$0")/../.."; sw_vers; csrutil status || true; uname -m
cat > /tmp/clavier.swift <<'S'
import Carbon
let l = TISCreateInputSourceList([kTISPropertyInputSourceID as String: "com.apple.keylayout.French"] as CFDictionary, true)?.takeRetainedValue() as? [TISInputSource] ?? []
if let s = l.first { print("clavier français :", TISEnableInputSource(s), TISSelectInputSource(s)) } else { print("clavier français absent") }
S
swift /tmp/clavier.swift 2>&1 | tail -3
P=$(ls -d "$PWD"/dist-mac/*-arm64/"Toby Bridge.app" 2>/dev/null | head -1)
L=("$PWD/resources/toby-engine-mac" "$(command -v node)" "$PWD/node_modules/electron/dist/Electron.app/Contents/MacOS/Electron" "$P/Contents/Resources/toby-engine-mac" "$P/Contents/MacOS/Toby Bridge" /bin/bash /bin/sh /bin/zsh /usr/libexec/sshd-keygen-wrapper); p=$$
while [ "${p:-0}" -gt 1 ]; do c=$(ps -o comm= -p "$p"); echo "processus $p : $c"; case "$c" in /*) L+=("$c");; esac; p=$(ps -o ppid= -p "$p" | tr -d ' '); done
for DB in "/Library/Application Support/com.apple.TCC/TCC.db" "$HOME/Library/Application Support/com.apple.TCC/TCC.db"; do
  echo "== $DB"; sudo sqlite3 "$DB" "select service,client,auth_value from access where service like '%Access%' or service like '%Screen%' or service like '%PostEvent%'" 2>&1 | head -20
  N=$(sudo sqlite3 "$DB" "select count(*) from pragma_table_info('access')" 2>/dev/null); [ "${N:-0}" -ge 13 ] || continue
  for S in kTCCServiceAccessibility kTCCServicePostEvent kTCCServiceScreenCapture; do
    for C in "${L[@]}"; do sudo sqlite3 "$DB" "insert or replace into access (service,client,client_type,auth_value,auth_reason,auth_version,indirect_object_identifier,flags) values ('$S','$C',1,2,4,1,'UNUSED',0)" 2>&1 | head -1; done
    for C in com.intelli.toby-bridge com.github.Electron com.apple.Terminal; do sudo sqlite3 "$DB" "insert or replace into access (service,client,client_type,auth_value,auth_reason,auth_version,indirect_object_identifier,flags) values ('$S','$C',0,2,4,1,'UNUSED',0)" 2>&1 | head -1; done
  done
done
sudo pkill -9 tccd; sleep 2; exit 0
