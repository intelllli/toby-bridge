toby.call('confirm:info').then((i)=>{if(!i)return;$('#why').textContent=i.why;$('#what').textContent=i.detail||i.tool;});
// Autoriser reste grisé un instant : impossible de valider par réflexe en tapant
$('#yes').disabled=true;setTimeout(()=>$('#yes').disabled=false,900);
$('#no').onclick=()=>toby.call('confirm:reply',false);$('#yes').onclick=(e)=>{if(e.isTrusted)toby.call('confirm:reply',true);};
let s=60;const t=()=>{$('#left').textContent='Refus automatique dans '+s--+' s';};t();setInterval(t,1000);$('#no').focus();
