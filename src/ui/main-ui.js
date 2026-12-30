let st={},total=10;const NOTE={tout:'Qui possède ton jeton peut tout faire sur cet ordinateur : garde-le secret.',demander:'La réponse passe par Muse : elle vaut pour cette action, ou pendant une heure si tu le choisis.',liste:'Tout le reste est refusé, sans question.'};const RUN=new Map();
const T=(tag,txt,cls)=>{const e=document.createElement(tag);e.textContent=txt;if(cls)e.className=cls;return e;};
const ms=(n)=>n==null?'':n<1000?n+' ms':(n/1000).toFixed(1).replace('.',',')+' s';
function tab(id){for(const t of document.querySelectorAll('.tab'))t.setAttribute('aria-selected',t.dataset.p===id);for(const p of document.querySelectorAll('.page'))p.classList.toggle('on',p.id===id);}
for(const t of document.querySelectorAll('.tab')){t.onclick=()=>tab(t.dataset.p);t.onkeydown=(e)=>{const d=e.key==='ArrowRight'?t.nextElementSibling:e.key==='ArrowLeft'?t.previousElementSibling:null;if(d){d.focus();tab(d.dataset.p);}};}
function led(el,k,txt){el.replaceChildren(T('i','','led '+k),txt);}
function draw(s){st=s;
 const rel={push:['on','instantanée (push)'],poll:['warn','ancien relais (ralenti)'],offline:['','hors ligne']}[s.relay];
 $('#mood').textContent=s.paused?'fait la sieste':!s.relayUrl?'attend son relais':s.relay==='offline'?'cherche le relais':'écoute';
 led($('#k-rel'),!s.relayUrl?'':s.paused?'warn':rel[0],!s.relayUrl?'relais à créer':s.paused?'coupée par toi':rel[1]);led($('#k-eng'),s.engine==='prêt'?'on':'warn',s.engine);
 $('#k-act').textContent=s.calls+(s.calls?' depuis le lancement, dernière en '+ms(s.lastMs):' pour l’instant');
 $('#k-front').textContent=s.front?s.front+' passage'+(s.front>1?'s':'')+' éclair':'jamais passé devant';$('#pause').textContent=s.paused?'Réveiller Toby':'Tout arrêter';$('#hot').textContent=s.hotkey?(s.mac?'Ctrl + Option + Espace':'Ctrl + Alt + Espace')+', depuis n’importe où':'Raccourci Ctrl+Alt+Espace déjà pris par une autre app';
 for(const i of document.querySelectorAll('[data-k]'))i.checked=!!s[i.dataset.k];
 const m=document.querySelector(`[name=mode][value=${s.mode}]`);if(m)m.checked=true;
 if(document.activeElement!==$('#url'))$('#url').value=s.relayUrl;
 $('#relmsg').textContent=s.relayInfo||(s.relay==='push'?'Connexion permanente : chaque ordre arrive immédiatement.':s.relay==='poll'?'Ce relais ne sait pas pousser les ordres. Lance l’assistant ci-dessous pour supprimer l’attente.':'Connexion en cours…');
 $('#webrow').hidden=!s.web;total=(s.mac?9:10)+(s.web?1:0);$('#s1').textContent=s.paused?'En pause : aucune action possible':s.relayInfo||'Prêt';$('#s2').textContent=s.modeLabel;$('#modenote').textContent=NOTE[s.mode]+' Pour tout arrêter : '+(s.mac?'Ctrl + Option + Espace.':'Ctrl + Alt + Espace.');$('#wiztxt').textContent=s.relayOld?'Ton relais marche, mais une version plus solide existe. Relance l’assistant pour le mettre à jour.':'Crée ton relais gratuit et connecte ton Muse, étape par étape.';$('#s3').textContent='v'+s.version;
}
const save=(o)=>toby.call('save',o).then(draw);
for(const i of document.querySelectorAll('[data-k]'))i.onchange=()=>save({[i.dataset.k]:i.checked});
for(const i of document.querySelectorAll('[name=mode]'))i.onchange=()=>save({mode:i.value});
$('#pause').onclick=()=>toby.call('pause');$('#web').onclick=()=>toby.call('browser:show');$('#wiz').onclick=()=>toby.call('wizard');
$('#apply').onclick=()=>save({relayUrl:$('#url').value});$('#url').onkeydown=(e)=>{if(e.key==='Enter')$('#apply').click();};
const flash=(t)=>{$('#tokmsg').textContent=t;setTimeout(()=>$('#tokmsg').textContent='',4000);};
$('#copy').onclick=()=>toby.call('token:copy').then(()=>flash('Copié.'));
$('#rules').onclick=()=>toby.call('muse:copy').then(()=>{$('#rules').textContent='Copié';setTimeout(()=>$('#rules').textContent='Copier',1800);});
let sure=0;$('#regen').onclick=()=>{if(Date.now()-sure>5000){sure=Date.now();$('#regen').textContent='Confirmer ?';flash('L’ancien ne marchera plus.');setTimeout(()=>$('#regen').textContent='Nouveau jeton…',5000);return;}sure=0;$('#regen').textContent='Nouveau jeton…';toby.call('token:regen').then(()=>flash('Nouveau jeton copié.'));};
// ---- journal ----
const body=$('#log tbody');
function add(e){const k=e.at+e.tool+e.text+e.depth;let r=RUN.get(k);if(!r){r=document.createElement('tr');const d=new Date(e.at);r.append(T('td',d.toLocaleTimeString('fr-FR')),T('td',(e.depth?'  ':'')+e.tool),T('td',e.text),T('td',''));if(e.depth)r.children[1].style.paddingLeft='16px';
  const box=$('#log'),stick=box.scrollHeight-box.scrollTop-box.clientHeight<40;body.append(r);while(body.children.length>300)body.firstChild.remove();if(stick)box.scrollTop=1e9;RUN.set(k,r);}
 r.children[3].textContent=e.state==='run'?'…':ms(e.ms);if(e.state!=='run')RUN.delete(k);if(e.state==='err')for(const c of r.children)c.classList.add('err');
 r.onclick=()=>{body.querySelector('.sel')?.classList.remove('sel');r.classList.add('sel');$('#detail').textContent=e.error||e.text||e.tool;};}
toby.on('log',add);toby.on('state',draw);toby.call('log:list').then((l)=>l.forEach(add));toby.call('state').then(draw);
$('#clear').onclick=()=>{body.replaceChildren();RUN.clear();toby.call('log:clear');};$('#file').onclick=()=>toby.call('log:open');
// ---- diagnostic ----
const tb=$('#test tbody');let n=0;
toby.on('selftest',(s)=>{let r=tb.querySelector('[data-n="'+CSS.escape(s.name)+'"]');if(!r){r=document.createElement('tr');r.dataset.n=s.name;r.append(T('td',''),T('td',s.name),T('td',''),T('td',''));tb.append(r);}
 if(s.state==='run'){r.children[0].textContent='…';r.scrollIntoView({block:'nearest'});return;}n++;$('#prog').style.width=Math.min(100,n/total*100)+'%';r.children[0].replaceChildren(T('i','','led '+(s.ok?'on':'')));r.children[2].textContent=s.note||(s.ok?'OK':'échec');r.children[2].title=s.note||'';if(!s.ok)r.children[2].className='err';r.children[3].textContent=ms(s.ms);});
$('#run').onclick=async()=>{tb.replaceChildren();n=0;$('#prog').style.width=0;$('#run').disabled=true;$('#testmsg').textContent='Test en cours…';const r=await toby.call('selftest').catch((e)=>({ok:false,steps:[]}));$('#run').disabled=false;const k=r.steps.filter((s)=>!s.ok).length;$('#testmsg').textContent=r.ok?'Tout fonctionne ici.':k+' point'+(k>1?'s':'')+' à regarder.';};
