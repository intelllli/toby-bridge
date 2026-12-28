// Glyphes de la barre de titre et raccourcis communs
const G={min:'M0 7h6v2H0z',max:'M0 0h9v9H0zM1 2v6h7V2z',close:'M0 0h2v1h1v1h2V1h1V0h2v1H7v1H6v1H5v1h1v1h1v1h1v1H6V6H5V5H3v1H2v1H0V6h1V5h1V4h1V3H2V2H1V1H0z'};
for(const b of document.querySelectorAll('.title button')){const k=b.dataset.w;b.innerHTML=`<svg width="${k==='close'?8:9}" height="${k==='close'?7:9}" shape-rendering="crispEdges"><path fill-rule="evenodd" d="${G[k]}"/></svg>`;b.onclick=()=>toby.call('win',k);}
addEventListener('blur',()=>document.querySelector('.title')?.classList.add('off'));addEventListener('focus',()=>document.querySelector('.title')?.classList.remove('off'));
if(!document.hasFocus())document.querySelector('.title')?.classList.add('off');
const $=(s)=>document.querySelector(s);
// Texte centré calé au pixel près : sans ça, la police pixel bave une fois sur deux
function snap(){for(const b of document.querySelectorAll('button:not(.tab):not(.i)')){if(b.closest('.title,.tb')||!b.textContent)continue;b.style.textIndent='';const r=document.createRange();r.selectNodeContents(b);const w=r.getBoundingClientRect().width,free=b.getBoundingClientRect().width-w;b.style.textIndent=Math.round(free)%2?'1px':'';}}
document.fonts.ready.then(()=>{snap();new MutationObserver(snap).observe(document.body,{subtree:true,childList:true,characterData:true,attributes:true,attributeFilter:['class']});});
