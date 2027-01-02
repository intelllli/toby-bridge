#!/bin/bash
# Tout l'appairage, touché au doigt par un test d'interface, avec un faux iPhone au bout.
# Usage : essai-appairage.sh SIMULATEUR DOSSIER NOM APP DONNEES FAUX_IPHONE XCTESTRUN [ARGUMENTS DE L'APP]
# DONNEES : commande qui affiche le dossier de données de Toby (l'app est installée par le test).
set -uo pipefail
SIM="$1"; OUT="$2"; NOM="$3"; APP="$4"; DONNEES="$5"; FAUX="$6"; PLAN="$7"; shift 7
R="$(mktemp -d)"; borne() { perl -e 'alarm shift; exec @ARGV' "$@"; }
donnees() { eval "$DONNEES"; }
journaux() { cat "$(donnees)"/Library/Logs/LoopCtrl/*.log 2>/dev/null; }
port() { journaux | grep -o "published, port [0-9]*" | tail -1 | grep -o "[0-9]*$"; }
attends() { until [ -e "$R/$1" ]; do sleep 0.3; done; }
(
    attends 1-coupe; "$FAUX" "$(port)" /dev/null coupe > "$R/coupe.txt" 2>&1; sleep 5; "$FAUX" "$(port)" /dev/null lache >> "$R/coupe.txt" 2>&1; touch "$R/1-fait"
    # SIGSTOP : gelé comme par iOS, 8 secondes
    attends 1b-endors; P="$(xcrun simctl spawn "$SIM" launchctl list | grep "$APP" | awk '{print $1}' | head -1)"; kill -STOP "$P"; sleep 8; kill -CONT "$P"; touch "$R/1b-fait"
    attends 2-appaire; "$FAUX" "$(port)" "$R/code" > "$R/appaire.txt" 2>&1 & F=$!
    until grep -q "code demandé" "$R/appaire.txt" 2>/dev/null; do kill -0 $F 2>/dev/null || break; sleep 0.3; done; touch "$R/2-connecte"
    attends 3-tape; cp "$(donnees)/Library/essai-code.txt" "$R/code"; wait $F
) & VEILLE=$!
TEST_RUNNER_TOBY_APP="$APP" TEST_RUNNER_TOBY_RELAIS="$R" TEST_RUNNER_TOBY_NOM="$NOM" TEST_RUNNER_TOBY_ARGS="$*" \
    borne 600 xcodebuild test-without-building -xctestrun "$PLAN" -destination "id=$SIM" > "$OUT/$NOM-doigt.log" 2>&1; CODE=$?
kill $VEILLE 2>/dev/null; cat "$R"/coupe.txt "$R"/appaire.txt 2>/dev/null
[ $CODE = 0 ] || grep -E "error:|failed|Terminating|crash" "$OUT/$NOM-doigt.log" | sort -u | cut -c1-400 | head -12
for f in "$R"/*.png; do [ -e "$f" ] && "$LIRE" "$f" && sips -Z 1100 "$f" --out "$OUT/$(basename "$f")" > /dev/null 2>&1; done
journaux > "$OUT/$NOM-journal.txt"; grep -i "pairing" "$OUT/$NOM-journal.txt" | tail -18
grep -E "App launched|Blocage de l'écran" "$OUT/$NOM-journal.txt" | head -12; grep -A28 -e "--- fil principal" "$OUT/$NOM-journal.txt" | head -60
# Le démarrage à froid du simulateur bloque dans le code d'Apple : on juge à partir du premier appairage
LONG="$(sed -n '/Pairing phase → waiting/,$p' "$OUT/$NOM-journal.txt" | grep -o "Blocage de l'écran : [0-9]*" | grep -o "[0-9]*$" | sort -n | tail -1)"
echo "    plus long blocage pendant l'appairage : ${LONG:-0} ms"
[ "${LONG:-0}" -lt 1000 ] || { echo "RATÉ  $NOM : l'écran s'est figé"; exit 1; }
grep -E "Endormi|Éveillé|Maintien|Son de|passe derrière|revient" "$OUT/$NOM-journal.txt" | head -20
grep -q "Endormi par iOS" "$OUT/$NOM-journal.txt" || { echo "RATÉ  $NOM : sommeil non détecté"; exit 1; }
grep -q "APPAIRÉ" "$R/appaire.txt" 2>/dev/null && [ $CODE = 0 ]
