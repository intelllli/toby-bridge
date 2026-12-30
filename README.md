# Toby Bridge

Toby relie ton Muse (ou tout agent compatible MCP) à ton ordinateur. Il agit en arrière-plan sur tes apps, ton terminal et tes fichiers, pendant que tu travailles.

**Installation** : le guide d'une page `docs/Guide-Toby-Bridge.pdf`. Il peut être envoyé tel quel à un Muse, qui accompagne ensuite la personne.

| Système | Fichier |
|---|---|
| Windows 10 et 11 | `Toby-Bridge-Setup-…exe` |
| Mac à puce M | `…mac-arm64` |
| Mac Intel | `…mac-x64` |

## Version 4

- **Un message, un appel.** `send_message` trouve la conversation (virgules, accents et émojis compris), écrit, joint, envoie et vérifie. Rien ne part si le destinataire ou le texte n'est pas confirmé. `read_messages` lit une conversation de la même façon.
- **Plus de texte en double.** Chaque champ est lu, remplacé en une fois, puis relu. Un ordre reçu deux fois n'est exécuté qu'une fois.
- **Les questions s'affichent dans Muse**, plus jamais sur l'ordinateur.
- **Muse parle moins** : 3 messages maximum par action. Les consignes se copient dans l'onglet Relais.
- **Coupures courtes invisibles** avec le nouveau relais.
- **Mac** : écriture en arrière-plan sans passer devant, clavier AZERTY respecté, fenêtre réduite comprise. Essayé sur un Mac à puce M sous macOS 27.

## Ce que Toby peut faire

| Accès | Effet |
|---|---|
| Tout autoriser | Muse fait tout avec tes droits, sans aucune question. |
| Demander | Avant de supprimer, installer, éteindre, modifier le système : une carte dans Muse. Accord pour une fois, ou pour une heure. |
| Liste blanche | Quelques apps et commandes. Le reste est refusé. |

Dans tous les cas :

- `Ctrl+Alt+Espace` (Mac : `Ctrl+Option+Espace`) coupe tout.
- Toby n'a jamais plus de droits que toi, et ne pilote pas sa propre fenêtre.
- Le contenu d'un champ mot de passe n'est jamais lu.
- Journal dans `~/.toby-bridge-audit.log`, sans le texte saisi dans les apps.

En mode « Demander », l'accord est transmis par Muse : Toby lui fait confiance. Le filtre reconnaît les commandes risquées courantes, ce n'est pas un bac à sable. Qui possède ton jeton peut agir sur ton ordinateur.

## Comment Toby évite de te déranger

1. **Accessibilité** : clics et textes passent directement à l'app.
2. **Écriture invisible** : pour les éditeurs riches (Teams, Slack, Notion…), le texte va à l'app visée, jamais à ta fenêtre. Ton presse-papiers est rendu.
3. **Bascule éclair** : en dernier recours, un court passage devant, quand tu ne tapes pas. Elle se désactive dans l'onglet Accès.

Si une app se met devant toute seule, Toby te rend la tienne.

## Relais

L'assistant le crée sur le compte Cloudflare de chacun. La clé demandée ne sert qu'une fois et n'est pas enregistrée. À la main : `cd relay && npm install && npx wrangler deploy`. Un relais de la version 3 continue de marcher ; relancer l'assistant le met à jour sans changer son adresse.

## Limites

- Apps administrateur sous Windows : hors d'atteinte.
- Jeux et apps sans accessibilité : captures et clics par coordonnées, moins fiables.
- Mac : autoriser Accessibilité et Enregistrement de l'écran. Les apps ne sont pas signées par un compte Apple payant, donc macOS redemande ces accords, et parfois l'accès au trousseau, après une mise à jour.

## Construire et tester

```bash
npm install
npm test                    # sans interface
npm run test:real           # autotest, sur un vrai Windows ou Mac
npm run test:banc           # écriture et envoi dans une fausse app de discussion
npm run dist                # Windows
npm run dist:mac            # Mac
```

Guide avec une autre adresse : `bash docs/build-guide.sh github.com/compte/depot`.

Licences : police rétro dérivée de Wine (LGPL), Nunito (OFL), nlohmann/json (MIT). L'écriture en arrière-plan sur Mac suit le principe de yabai et cua-driver (MIT).
