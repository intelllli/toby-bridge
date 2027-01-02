# Toby iPhone

Muse utilise les apps de l'iPhone par ton relais, sans ordinateur. iOS 27 recommandé.

## Compiler l'IPA

Sur [Codemagic](https://codemagic.io), en compte perso : **Add application** › **Other** › adresse de ce dépôt › **Public repository**, puis lance « Toby iPhone (IPA) ». L'IPA est dans les artefacts.

Sur un Mac avec Xcode 27.2, xcodegen et Rust : `printf 'DEVELOPMENT_TEAM =\n' > Config/Local.xcconfig && DEVICE_ONLY=1 make ipa UNSIGNED=1`.

## Installer

1. Installe `Toby-<version>.ipa` avec SideStore, ou ajoute-le dans LiveContainer (3.8.18 ou plus récent, en plein écran, pas en multitâche). Dans LiveContainer, ouvrir une autre app arrête Toby.
2. Active le mode développeur : Réglages › Confidentialité et sécurité.
3. Installe LocalDevVPN depuis l'App Store.
4. Ouvre Toby et suis les trois étapes, puis touche **Démarrer**.

Après un redémarrage de l'iPhone, reconnecte LocalDevVPN et rouvre Toby : il remet ses outils tout seul en Wi-Fi.

## Limites

- Toby agit sur l'écran, au premier plan : iOS ne permet pas d'utiliser une app cachée.
- L'iPhone doit être déverrouillé.
- Banques, paiements, mots de passe : bloqués.

Basé sur LoopCtrl (Apache 2.0), voir `NOTICE-TOBY.md`.
