let st={},i=0,steps=[],busy=false;const led=(k,t)=>{const a=document.createElement('i');a.className='led '+k;return[a,t];};
const go=(n)=>{i=Math.max(0,Math.min(steps.length-1,n));steps.forEach((s,j)=>s.classList.toggle('on',j===i));$('#toc').replaceChildren(...steps.map((s,j)=>{const l=document.createElement('li');l.textContent=s.dataset.t;l.className=j===i?'on':j<i?'ok':'';return l;}));draw(st);};
let up=null;function draw(s){st=s;if(!steps.length){up=s.update;steps=[...document.querySelectorAll('.st')].filter((e)=>'mac' in e.dataset?s.mac&&!(up&&s.trusted):!(up&&e.dataset.t==='Relais'));
 if(up){steps[0].dataset.t='Accès';$('#h0').textContent='Toby '+s.version.split('.')[0]+' est prêt';$('#p0').textContent='Les questions s’affichent maintenant dans Muse, plus jamais sur ton écran. Choisis ce que je peux faire :';$('#h1').textContent='Mets Muse à jour';$('#tk').textContent='Seulement si Muse le redemande, dans sa fenêtre sécurisée.';}return go(0);}
 const t=steps[i].dataset.t,last=i===steps.length-1;$('#prev').disabled=i===0||busy;$('#next').textContent=last?'Terminer':'Suivant >';$('#cancel').hidden=last;$('#next').disabled=busy||(t==='Relais'&&!s.relayUrl)||(t==='Autorisations'&&!s.trusted);
 const m=document.querySelector(`[name=mode][value=${s.mode}]`);if(m)m.checked=true;
 $('#ax').replaceChildren(...led(s.trusted?'on':'',s.trusted?'Accordée':'En attente'));$('#sc').replaceChildren(...led(s.screen?'on':'',s.screen?'Accordée':'Facultative'));
 if(!busy&&s.relayUrl){$('#rmsg').replaceChildren(...led(s.relay==='push'?'on':'warn',s.relay==='push'?'Relais connecté : '+s.relayUrl.replace('https://',''):'Connexion à '+s.relayUrl.replace('https://','')+'…'));if(s.relay==='push')$('#bar').style.width='100%';}
 $('#hi').replaceChildren(...led(s.muse?'on':'warn',s.muse?'Muse m\u2019a trouvé !':'J\u2019attends le premier message de Muse…'));
 $('#fin').textContent=s.muse?'Muse est relié à cet ordinateur.':'Il ne reste plus qu\u2019à coller le message dans Muse.';$('#hk').textContent='Pour tout arrêter d\u2019un coup : '+(s.mac?'Ctrl + Option + Espace':'Ctrl + Alt + Espace')+'.';}
toby.on('state',draw);toby.call('state').then(draw);setInterval(()=>st.mac&&toby.call('state').then(draw),1500);
$('#prev').onclick=()=>go(i-1);$('#next').onclick=()=>i===steps.length-1?toby.call('win','close'):go(i+1);$('#cancel').onclick=()=>toby.call('win','close');
for(const r of document.querySelectorAll('[name=mode]'))r.onchange=()=>toby.call('save',{mode:r.value}).then(draw);
$('#axb').onclick=()=>toby.call('perm','ax');$('#scb').onclick=()=>toby.call('perm','screen');
$('#key').onclick=()=>toby.call('open','key');$('#k').oninput=()=>$('#mk').disabled=$('#k').value.trim().length<30;$('#k').onkeydown=(e)=>{if(e.key==='Enter')$('#mk').click();};
let p=0;toby.on('relay-step',(t)=>{p=Math.min(92,p+24);$('#bar').style.width=p+'%';$('#rmsg').textContent=t+'…';});
$('#mk').onclick=async()=>{busy=true;p=4;$('#mk').disabled=true;$('#rmsg').className='';draw(st);const r=await toby.call('relay:create',$('#k').value,$('#acc').hidden?undefined:$('#acc').value);busy=false;
 if(r.ok){$('#k').value='';$('#acc').hidden=true;$('#bar').style.width='100%';if(!r.live)$('#rmsg').textContent='Relais créé. Cloudflare met parfois quelques minutes à activer une nouvelle adresse.';}
 else{$('#bar').style.width=0;$('#mk').disabled=false;$('#rmsg').textContent=r.error;if(r.accounts){$('#acc').replaceChildren(...r.accounts.map((a)=>new Option(a.name,a.id)));$('#acc').hidden=false;}return void($('#next').disabled=!st.relayUrl);}toby.call('state').then(draw);};
const own=()=>{$('#own').hidden=false;$('#u').focus();};$('#have').onclick=own;$('#have').onkeydown=(e)=>{if(e.key==='Enter')own();};$('#use').onclick=()=>toby.call('save',{relayUrl:$('#u').value}).then(draw);
const done=(b,t)=>{const o=b.textContent;b.textContent=t;setTimeout(()=>b.textContent=o,1800);};$('#cm').onclick=()=>toby.call('muse:copy').then(()=>done($('#cm'),'Copié'));$('#ct').onclick=()=>toby.call('token:copy').then(()=>done($('#ct'),'Copié (90 s)'));
