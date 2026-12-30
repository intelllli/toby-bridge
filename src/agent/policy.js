'use strict';
// Accès, trois modes. « tout » : aucun filtre, aucune question. « demander » : les actions risquées attendent un accord
// donné dans Muse. « liste » : quelques apps et commandes seulement.
// Ce filtre attrape les accidents et les demandes douteuses ; ce n'est PAS un bac à sable.
const path = require('node:path');
const os = require('node:os');
const HOME = os.homedir();

const LIST_COMMANDS = new Set(['git', 'node', 'npm', 'npx', 'pnpm', 'yarn', 'dotnet', 'java', 'mvn', 'gradle', 'python', 'py', 'pip', 'code', 'where', 'whoami', 'hostname', 'ipconfig', 'tasklist']);
const LIST_APPS = new Set(['vscode', 'explorer', 'notepad', 'teams', 'outlook']);
const LIST_BLOCKED_TOOLS = new Set(['shell', 'job']);

// Accord demandé à chaque fois : jamais « pendant 1 h »
const ALWAYS = [
  [/Set-MpPreference|Add-MpPreference|DisableRealtimeMonitoring|WinDefend|MpCmdRun|netsh\s+(advfirewall|firewall)|Set-NetFirewall|New-NetFirewall/i, 'touche à la protection de Windows'],
  [/lsass|mimikatz|sekurlsa|cmdkey|vaultcmd|CredEnumerate|Login Data|\\Microsoft\\(Credentials|Protect|Vault)|\breg(\.exe)?\s+save\b/i, 'touche aux mots de passe enregistrés'],
  [/\bsecurity\s+(find|dump|export|unlock|add|delete)|csrutil|spctl|tccutil|TCC\.db|Library\/Keychains|dscl\b/i, 'touche à la sécurité ou au trousseau du Mac'],
  [/toby-bridge[\\/]+settings\.json|toby-engine|TOBY_BRIDGE/i, 'touche à Toby Bridge lui-même'],
  [/-e(nc|ncodedcommand)?\s+[A-Za-z0-9+/=]{40,}|FromBase64String/i, 'contient du code masqué']
];
const RISKY = [
  [/\bsudo\b|\blaunchctl\b|LaunchAgents|LaunchDaemons|\bcrontab\b|\bdefaults\s+(write|delete)\b|\bpmset\b|with administrator privileges/i, 'modifie le système'],
  [/\b(diskutil|dd\s+if=|mkfs|killall|pkill|halt|reboot)\b|\bbrew\s+(install|uninstall|remove)\b|(curl|wget).*\|\s*(ba|z)?sh\b/i, 'agit sur le système ou installe du code'],
  [/\b(Remove-Item|rmdir|rd|del|erase|rm|ri|unlink)\b|Clear-(Content|RecycleBin)|\.Delete\(/i, 'supprime des fichiers'],
  [/\bformat(\.com)?\s+[a-z]:|\b(diskpart|Format-Volume|Clear-Disk|cipher\s+\/w|vssadmin|bcdedit)\b/i, 'agit sur les disques'],
  [/\b(shutdown|logoff|Restart-Computer|Stop-Computer)\b/i, 'éteint ou redémarre le PC'],
  [/\b(taskkill|Stop-Process|spps|kill|Stop-Service|sc(\.exe)?\s+(delete|stop|config))\b/i, 'arrête un programme'],
  [/\breg(\.exe)?\s+(add|delete|import)\b|(Set|New|Remove)-ItemProperty|HK(LM|CU):|HKEY_/i, 'modifie le registre'],
  [/\b(schtasks|Register-ScheduledTask|New-Service|net\s+(user|localgroup)|runas)\b|-Verb\s+RunAs|Startup\\/i, 'modifie le système ou les comptes'],
  [/\b(iex|Invoke-Expression)\b|DownloadString|DownloadFile|Start-BitsTransfer|certutil.*-urlcache|(iwr|curl|wget|Invoke-WebRequest).*(-o\b|-OutFile|\|)/i, 'télécharge ou exécute du code'],
  [/\b(msiexec|winget\s+(install|uninstall|upgrade)|choco\s+(install|uninstall))\b/i, 'installe ou désinstalle un logiciel'],
  [/git\s+(push\s+.*(-f\b|--force)|reset\s+--hard|clean\s+-)/i, 'réécrit un dépôt git'],
  [/Set-ExecutionPolicy/i, 'change la politique PowerShell']
];
const SECRET_PATH = /[\\/]\.(ssh|aws|gnupg|azure|kube)([\\/]|$)|id_(rsa|ed25519|ecdsa)|[\\/](Login Data|Cookies|Local State|key4\.db|logins\.json)$|\\Microsoft\\(Credentials|Protect|Vault)|[\\/]toby-bridge[\\/]|\/Library\/Keychains(\/|$)|\.(pfx|p12|kdbx|ppk)$/i;

function expand(p) {
  let s = String(p || '').trim();
  if (!s) return HOME;
  s = s.replace(/^~(?=$|[\\/])/, HOME).replace(/%([^%]+)%/g, (m, v) => process.env[v] ?? m);
  return path.resolve(HOME, s);
}
function insideHome(p) {
  const r = path.relative(HOME, p);
  return r === '' || (!r.startsWith('..') && !path.isAbsolute(r));
}
function modeOf(s) { return s.mode === 'tout' || s.mode === 'liste' ? s.mode : 'demander'; }
function checkText(text) {
  for (const [re, why] of ALWAYS) if (re.test(text)) return { ask: true, why, always: true };
  for (const [re, why] of RISKY) if (re.test(text)) return { ask: true, why };
  return { ask: false };
}
// → { ok } | { ask, why, detail } | { deny }
function check(tool, a, settings) {
  const mode = modeOf(settings), list = mode === 'liste'; if (mode === 'tout') return { ok: true };
  if (list && LIST_BLOCKED_TOOLS.has(tool)) return { deny: 'Terminal libre désactivé (mode Liste blanche). La personne peut changer de mode dans Toby Bridge, onglet Accès.' };
  if (tool === 'shell') return { ...checkText(String(a.command || '')), detail: String(a.command || '') };
  if (tool === 'run_command') {
    const exe = path.basename(String(a.command || '')).toLowerCase().replace(/\.(exe|cmd|bat)$/, '');
    if (list && !LIST_COMMANDS.has(exe)) return { deny: 'Commande hors liste blanche : ' + exe };
    const line = [a.command, ...(Array.isArray(a.args) ? a.args : [])].join(' ');
    return { ...checkText(line), detail: line };
  }
  if (tool === 'open_app') {
    const app = String(a.app || '').toLowerCase();
    if (list && !LIST_APPS.has(app)) return { deny: 'App hors liste blanche : ' + a.app };
    const line = [a.app, a.target, a.args].filter(Boolean).join(' ');
    if (/^\\\\|\.(ps1|vbs|js|hta|bat|cmd|scr|msi|reg|command|pkg|dmg|sh|scpt)$/i.test(String(a.target || a.app || '').trim())) return { ask: true, why: 'lance un script ou un installeur', detail: line };
    return { ...checkText(line), detail: line };
  }
  if (tool === 'download') {
    if (!/^https:\/\//i.test(String(a.url || ''))) return { deny: 'Téléchargement en https uniquement.' };
    if (/\.(exe|msi|bat|cmd|ps1|vbs|js|hta|scr|dll|dmg|pkg|sh|command|jar|reg|lnk)([?#\s]|$)/i.test(a.url + ' ' + (a.name || '')) || /\.(exe|msi|bat|cmd|ps1|dmg|pkg|sh|command)$/i.test(a.name || '')) return { ask: true, why: 'télécharge un programme', detail: a.url };
  }
  if (tool === 'attach_file' || tool === 'send_message') { for (const f of [].concat(a.path || [])) if (SECRET_PATH.test(expand(f))) return { ask: true, why: 'envoie un fichier de secrets', detail: String(f), always: true }; if (a.url) return check('download', a, settings); }
  if (tool === 'read_file' || tool === 'write_file' || tool === 'list_dir' || tool === 'find_files') {
    const p = expand(a.path);
    if (SECRET_PATH.test(p)) return { ask: true, why: 'touche à un fichier de secrets', detail: p, always: true };
    if (list && !insideHome(p)) return { deny: 'Hors de ton dossier utilisateur (mode Liste blanche).' };
    if (tool === 'write_file') {
      if (/[\\/]Startup[\\/]/i.test(p)) return { ask: true, why: 'ajoute un programme au démarrage', detail: p };
      if (!insideHome(p)) return { ask: true, why: 'écrit hors de ton dossier utilisateur', detail: p };
    }
  }
  return { ok: true };
}
module.exports = { check, modeOf, expand, insideHome, HOME };
