# Toby Bridge

Toby relie ton Muse (ou tout agent compatible MCP) à ton ordinateur. Il agit en arrière-plan sur tes apps, ton terminal et tes fichiers, pendant que tu travailles.

**Installation** : le guide d'une page `docs/Guide-Toby-Bridge.pdf`. Il peut être envoyé tel quel à un Muse, qui accompagne ensuite la personne.

| Système | Fichier |
|---|---|
| Windows 10 et 11 | `Toby-Bridge-Setup-…exe` |
| Mac à puce M | `…mac-arm64` |
| Mac Intel | `…mac-x64` |

## Comment Toby évite de te déranger

1. **Accessibilité** : clics et textes passent directement à l'app.
2. **Écriture invisible** : pour les éditeurs riches (Teams, Notion…), les touches vont à l'app visée, jamais à ta fenêtre.
3. **Bascule éclair** : en dernier recours sous Windows, environ 0,1 s devant, quand tu ne tapes pas. Elle se désactive dans l'onglet Accès, et l'onglet Général compte les passages.

Si une app se met devant toute seule, Toby te rend la tienne.

## Garde-fous

- Supprimer, installer, éteindre, modifier le système, télécharger un programme : Toby demande. Sans réponse en 60 s, c'est non.
- Mots de passe enregistrés, trousseau, antivirus : il demande toujours. Champs mot de passe : jamais lus ni remplis.
- `Ctrl+Alt+Espace` (Mac : `Ctrl+Option+Espace`) coupe tout.
- Journal dans `~/.toby-bridge-audit.log`, sans le texte saisi dans les apps.

Ce filtre reconnaît les commandes risquées courantes, ce n'est pas un bac à sable. Qui possède ton jeton peut agir sur ton ordinateur.

## Relais

L'assistant le crée sur le compte Cloudflare de chacun. La clé demandée ne sert qu'une fois et n'est pas enregistrée. À la main : `cd relay && npm install && npx wrangler deploy`.

## Limites

- Apps administrateur sous Windows : hors d'atteinte.
- Jeux et apps sans accessibilité : captures et clics par coordonnées, moins fiables.
- Mac : autoriser Accessibilité et Enregistrement de l'écran. Les apps ne sont pas signées par un compte Apple payant, donc macOS redemande ces accords après une mise à jour.

## Construire

```bash
npm install
npm test             # sans interface
npm run test:real    # sur un vrai Windows ou Mac
npm run dist         # Windows
npm run dist:mac     # Mac
```

Chaque envoi sur `main` compile et teste sur Windows et macOS. Un tag `v3.1.0` publie les installeurs et le guide.
Guide avec une autre adresse : `bash docs/build-guide.sh github.com/compte/depot`.

Licences : police rétro dérivée de Wine (LGPL), Nunito (OFL), nlohmann/json (MIT).
