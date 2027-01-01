#!/bin/bash
# Compile le faux iPhone à partir des sources d'idevice. Usage : faux-iphone.sh SOURCES_IDEVICE DOSSIER → chemin du programme
set -euo pipefail
. "$HOME/.cargo/env" 2>/dev/null || true
ICI="$(cd "$(dirname "$0")" && pwd)"; TRAVAIL="$2"; mkdir -p "$TRAVAIL"
# Sources absentes quand la bibliothèque vient du cache
[ -d "$1/idevice" ] || git clone -q --depth 1 --branch v0.1.68 https://github.com/jkcoxson/idevice.git "$1" >&2
rm -rf "$TRAVAIL/idevice" "$TRAVAIL/src"; cp -R "$ICI/faux-iphone/." "$TRAVAIL/"; cp -R "$1/idevice" "$TRAVAIL/idevice"
F="$TRAVAIL/idevice/src/remote_pairing/mod.rs"
# Un iPhone demande un nouvel appairage, et dit qui il est
perl -0pi -e 's/"attemptPairVerify": true/"attemptPairVerify": false/; s/"remotepairing_serial_number": "AAAAAAAAAAAA",/"remotepairing_serial_number": "AAAAAAAAAAAA",\n            "remotepairing_udid": "00008110-001A2B3C00000000",/' "$F"
grep -q '"attemptPairVerify": false' "$F" && grep -q remotepairing_udid "$F"
(cd "$TRAVAIL" && cargo build -q >&2)
echo "$TRAVAIL/target/debug/faux-iphone"
