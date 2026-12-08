#include "rb/diag/diag_api.hpp"

namespace rb::diag {

namespace {

// panel-control-web E1 (T3b, plan section 2.1): two static pages in flash, built at compile time from one shell that
// follows the owner's mockup (02-DOCS/wiki/sdd/plans/assets/panel-control-web-e1-mockup.png): a dark header
// (brand, connection), a side menu (Panel, Unidades, Fuentes, microSD, Wi-Fi, Registros) that becomes a drawer
// below 768 px, a separate access screen for the token, and the project's own line icons (one inline SVG sprite).
//   /      the control panel: reads GET /api/state every 2 s while the tab is visible
//   /logs  the log viewer of E0: GET /api/logs and /api/status
// Both only read. The token lives in sessionStorage ("rbtok"), gone when the tab closes; every text goes in with
// textContent, never as HTML; no external resource (the CSP stays default-src 'none'). The pages are ASCII:
// accents are HTML entities or \u escapes.

#define RB_PAGE_HEAD(title)                                                                                      \
    "<!doctype html>\n<html lang=\"es\"><head><meta charset=\"utf-8\">"                                          \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>" title "</title><style>"

#define RB_SHELL_CSS R"CSS(
:root{--hd:#22303f;--side:#f2f3f1;--on:#e3e5e1;--fg:#1d1d1b;--mut:#6b6b66;--line:#dcdcd8;--ok:#1e7b34;--warn:#8a5a00;--err:#b3261e;--acc:#1f5fbf}
*{box-sizing:border-box}html,body{margin:0}body{background:#fff;color:var(--fg);font:14px system-ui,-apple-system,"Segoe UI",sans-serif}
.i{width:16px;height:16px;fill:none;stroke:currentColor;stroke-width:1.5;stroke-linecap:round;stroke-linejoin:round;vertical-align:-3px;flex:none}
header{background:var(--hd);color:#fff;height:48px;display:flex;align-items:center;gap:10px;padding:0 16px;position:sticky;top:0;z-index:6}
.brand{display:flex;align-items:center;gap:8px;font-weight:600}.brand .i{width:20px;height:20px}
#conn{margin-left:auto;display:flex;align-items:center;gap:6px;color:#aab4be}#conn.ok{color:#9fe3b4}#conn.ok #connt{color:#dfe5ea}
#ham{display:none;background:none;border:0;color:#fff;padding:4px;cursor:pointer}#ham .i{width:20px;height:20px}
.wrap{display:flex;min-height:calc(100vh - 48px)}
nav{width:128px;flex:none;background:var(--side);padding:8px 0;display:flex;flex-direction:column;position:sticky;top:48px;height:calc(100vh - 48px);overflow-y:auto}
nav a{display:flex;align-items:center;gap:8px;padding:8px 10px;color:var(--fg);text-decoration:none}
nav a:hover,nav a:focus-visible{background:var(--on)}nav a.on{font-weight:600;background:var(--on)}
nav a[aria-disabled="true"]{color:#a5a5a0;cursor:not-allowed;background:none}
nav #salir{margin-top:auto;color:var(--mut)}
main{flex:1;min-width:0;padding:16px 20px}
h1{font-size:24px;font-weight:600;margin:4px 0 14px}h2{font-size:14px;font-weight:600;margin:18px 0 8px}
.card{border:1px solid var(--line);border-radius:6px;background:#fff;padding:10px 12px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.lbl{color:var(--mut);font-size:13px}.ok{color:var(--ok);font-weight:600}.warn{color:var(--warn);font-weight:600}.err{color:var(--err);font-weight:600}
.note{color:var(--mut);font-size:13px;margin:0 0 12px}footer{color:var(--mut);font-size:12px;margin-top:16px}
#login{display:flex;justify-content:center;padding:48px 16px}#login .card{width:100%;max-width:340px;text-align:center;padding:24px}
#login .big{width:28px;height:28px;color:var(--mut)}#login input{width:100%;margin:12px 0 8px;padding:8px;font:inherit;border:1px solid var(--line);border-radius:4px}
#login button{width:100%;padding:8px;font:inherit;font-weight:600;color:#fff;background:var(--hd);border:0;border-radius:4px;cursor:pointer}
[hidden]{display:none!important}
@media (max-width:767px){#ham{display:block}nav{position:fixed;top:48px;left:0;bottom:0;z-index:5;width:200px;transform:translateX(-105%);transition:transform .15s;box-shadow:2px 0 8px #0003}
nav.open{transform:none}main{padding:12px}}
@media (max-width:479px){.grid{grid-template-columns:1fr}}
)CSS"

// The project's own line icons, 16x16, drawn for RetroBridge (no third-party icon set).
#define RB_SHELL_SPRITE R"SVG(<svg hidden><defs>
<symbol id="i-pad" viewBox="0 0 16 16"><rect x="1.5" y="4.5" width="13" height="8" rx="3"/><path d="M4.5 7v3M3 8.5h3"/><circle cx="10.6" cy="7.8" r=".6"/><circle cx="12.2" cy="9.4" r=".6"/></symbol>
<symbol id="i-grid" viewBox="0 0 16 16"><rect x="2" y="2" width="5" height="5" rx="1"/><rect x="9" y="2" width="5" height="5" rx="1"/><rect x="2" y="9" width="5" height="5" rx="1"/><rect x="9" y="9" width="5" height="5" rx="1"/></symbol>
<symbol id="i-disc" viewBox="0 0 16 16"><circle cx="8" cy="8" r="6"/><circle cx="8" cy="8" r="1.6"/></symbol>
<symbol id="i-server" viewBox="0 0 16 16"><rect x="2" y="2.5" width="12" height="4.5" rx="1"/><rect x="2" y="9" width="12" height="4.5" rx="1"/><path d="M4.5 4.75h1.5M4.5 11.25h1.5"/></symbol>
<symbol id="i-folder" viewBox="0 0 16 16"><path d="M1.5 4.5a1 1 0 0 1 1-1H6l1.5 1.5h6a1 1 0 0 1 1 1V12a1 1 0 0 1-1 1h-11a1 1 0 0 1-1-1z"/></symbol>
<symbol id="i-wifi" viewBox="0 0 16 16"><path d="M1.5 6.2a9.5 9.5 0 0 1 13 0M3.8 8.7a6.2 6.2 0 0 1 8.4 0M6 11.2a3 3 0 0 1 4 0"/><circle cx="8" cy="13.3" r=".5"/></symbol>
<symbol id="i-term" viewBox="0 0 16 16"><rect x="1.5" y="2.5" width="13" height="11" rx="1.5"/><path d="M4 6l2.5 2L4 10M8 10.5h4"/></symbol>
<symbol id="i-tape" viewBox="0 0 16 16"><rect x="1.5" y="3.5" width="13" height="9" rx="1"/><circle cx="5.5" cy="7.5" r="1.3"/><circle cx="10.5" cy="7.5" r="1.3"/><path d="M4 12.5l1-2h6l1 2"/></symbol>
<symbol id="i-lock" viewBox="0 0 16 16"><rect x="3" y="7" width="10" height="7" rx="1"/><path d="M5.5 7V5a2.5 2.5 0 0 1 5 0v2"/></symbol>
<symbol id="i-menu" viewBox="0 0 16 16"><path d="M2 4h12M2 8h12M2 12h12"/></symbol>
</defs></svg>
<div hidden><svg class="i" id="tpl-i"><use href="#i-disc"></use></svg></div>
<header><button id="ham" type="button" aria-label="Men&uacute;" aria-expanded="false" aria-controls="nav"><svg class="i"><use href="#i-menu"></use></svg></button>
<span class="brand"><svg class="i"><use href="#i-pad"></use></svg>RetroBridge Chile</span>
<span id="conn"><svg class="i"><use href="#i-wifi"></use></svg><span id="connt">Sin conexi&oacute;n</span></span></header>
<section id="login" hidden><div class="card"><svg class="i big"><use href="#i-lock"></use></svg><h1>Acceso</h1>
<p class="note">Escribe el token guardado en la microSD (retrobridge-diag.txt).</p>
<input id="tok" type="password" autocomplete="off" placeholder="token" aria-label="Token"><button id="entrar" type="button">Entrar</button>
<p id="lmsg" class="err" role="alert"></p></div></section>
<div class="wrap" id="app" hidden><nav id="nav" aria-label="Secciones">
<a href="/#panel" data-v="panel"><svg class="i"><use href="#i-grid"></use></svg>Panel</a>
<a href="/#unidades" data-v="unidades"><svg class="i"><use href="#i-disc"></use></svg>Unidades</a>
<a href="/#fuentes" data-v="fuentes"><svg class="i"><use href="#i-server"></use></svg>Fuentes</a>
<a href="/#microsd" data-v="microsd"><svg class="i"><use href="#i-folder"></use></svg>microSD</a>
<a href="/#wifi" data-v="wifi"><svg class="i"><use href="#i-wifi"></use></svg>Wi-Fi</a>
<a href="/logs" data-v="logs"><svg class="i"><use href="#i-term"></use></svg>Registros</a>
<a href="#" id="salir">Salir</a></nav><main>)SVG"

// The shell's script, after the page's: the page defines start() (connected, first time) and wake() (the tab is
// visible again). Any HTTP answer means the FujiNet is there: "Conectado" for 5 s after the last one, so with the
// 1 s tick of conn() "Sin conexion" shows within 6 s (UI-A5). Back on the tab, the same 5 s of grace (plan 2.1).
// gen changes on every logout: a poll that was in flight then drops its answer and does not reschedule.
#define RB_SHELL_JS R"JS(
let lastOk=0,gen=0,waitSince=0;
function conn(){const ok=!!tok&&(Date.now()-lastOk<5000||waitSince>0&&Date.now()-waitSince<12000);$("conn").className=ok?"ok":"";$("connt").textContent=ok?"Conectado":"Sin conexi\u00f3n"}
async function get(p){let r;try{r=await fetch(p,{headers:{"X-RB-Token":tok},cache:"no-store"})}catch(_){throw new Error("La FujiNet no responde")}
lastOk=Date.now();conn();
if(r.status===401){logout("Token incorrecto");throw new Error("token")}
if(r.status===429)throw new Error("Bloqueado 60 s por intentos fallidos");
if(!r.ok)throw new Error("HTTP "+r.status);return r}
function ic(id){const s=$("tpl-i").cloneNode(true);s.removeAttribute("id");s.firstChild.setAttribute("href","#"+id);return s}
function el(t,c,x){const e=document.createElement(t);if(c)e.className=c;if(x!=null)e.textContent=x;return e}
function showLogin(m){tok="";gen++;try{sessionStorage.removeItem("rbtok");sessionStorage.removeItem("rbwtok");sessionStorage.removeItem("rbop")}catch(_){}$("app").hidden=true;$("login").hidden=false;
$("lmsg").textContent=m;$("tok").value="";$("tok").focus();conn()}
function logout(m){showLogin(m)}
function showApp(){$("login").hidden=true;$("app").hidden=false;conn();start()}
$("entrar").onclick=async()=>{const t=$("tok").value.trim();if(!t)return;tok=t;$("lmsg").textContent="";
try{await get("/api/status");try{sessionStorage.setItem("rbtok",tok)}catch(_){}showApp()}
catch(e){if(e.message!=="token"){tok="";$("lmsg").textContent=e.message;conn()}}};
$("tok").onkeydown=e=>{if(e.key==="Enter")$("entrar").click()};
const nav=$("nav"),ham=$("ham");
function menu(o){nav.classList.toggle("open",o);ham.setAttribute("aria-expanded",o?"true":"false")}
ham.onclick=e=>{e.stopPropagation();menu(!nav.classList.contains("open"))};
document.addEventListener("keydown",e=>{if(e.key==="Escape")menu(false)});
document.addEventListener("click",e=>{if(!nav.contains(e.target))menu(false)});
nav.addEventListener("click",e=>{const a=e.target.closest("a");if(!a)return;
if(a.getAttribute("aria-disabled")==="true"){e.preventDefault();return}menu(false)});
$("salir").onclick=e=>{e.preventDefault();logout("")};
document.addEventListener("visibilitychange",()=>{if(!document.hidden&&tok){lastOk=Date.now();conn();wake()}});
setInterval(conn,1000);
try{tok=sessionStorage.getItem("rbtok")||""}catch(_){}
if(tok)showApp();else showLogin("");
)JS"

#define RB_PAGE_END "</main></div><script>\n\"use strict\";\nconst $=id=>document.getElementById(id);let tok=\"\";\n"

// ---- / : the control panel ------------------------------------------------------------------------------------
constexpr const char kPanel[] = RB_PAGE_HEAD("RetroBridge panel") RB_SHELL_CSS R"CSS(
.drv{display:flex;align-items:flex-start;justify-content:space-between;gap:8px;min-height:40px}
.dn{display:flex;align-items:center;gap:8px}.dv{color:var(--mut);font-size:13px;text-align:right;overflow-wrap:anywhere}
.ro{display:block;color:var(--warn);font-size:12px}.full .dv{text-align:left}
.rows .row{display:flex;align-items:center;gap:8px;padding:10px 0;border-top:1px solid var(--line)}.rows .row:first-child{border-top:0}
.val{margin-top:4px}.mot{display:block;font-size:12px;color:var(--mut)}.mot.on{color:var(--ok);font-weight:600}
.go{display:flex;align-items:center;gap:8px;flex:1;color:inherit;text-decoration:none}.go:hover .fn,.go:focus .fn{text-decoration:underline}
.fn{flex:1;overflow-wrap:anywhere}.tag{font-size:11px;font-weight:600;padding:1px 6px;border:1px solid var(--line);border-radius:6px;color:var(--mut)}
.crumbs{margin:4px 0 8px;overflow-wrap:anywhere}.crumbs a,.up,.up{display:inline-block;margin:4px 0 8px}.pager{display:flex;gap:8px;margin:4px 0 8px}.pager button{font:inherit;cursor:pointer}.pager button:disabled{opacity:.4;cursor:default}
.bars{display:inline-flex;align-items:flex-end;gap:2px;height:14px;vertical-align:middle}.bars i{width:4px;background:var(--line);border-radius:1px}
.bars i:nth-child(1){height:25%}.bars i:nth-child(2){height:50%}.bars i:nth-child(3){height:75%}.bars i:nth-child(4){height:100%}.bars i.on{background:var(--ok)}
.drv{flex-wrap:wrap}.act{display:flex;flex-wrap:wrap;gap:6px;margin-top:8px;flex-basis:100%}.act .lbl{flex-basis:100%}
.act button,.ub button{font:inherit;cursor:pointer;padding:4px 10px;color:inherit;background:transparent;border:1px solid var(--line);border-radius:4px}.act button:disabled{opacity:.4;cursor:default}.ub input{padding:6px;font:inherit;border:1px solid var(--line);border-radius:4px;margin:8px 6px 0 0}
.drv.hi{outline:2px solid var(--ok)}.msg{padding:10px 12px;border:1px solid var(--line);border-left:4px solid var(--mut);border-radius:6px;margin:8px 0}.msg.ok{border-left-color:var(--ok)}.msg.err{border-left-color:var(--err)}.msg.warn{border-left-color:var(--warn)}
.dlg{position:fixed;inset:0;background:rgba(0,0,0,.45);display:flex;align-items:center;justify-content:center;padding:16px;z-index:20}.dlg .card{max-width:420px;width:100%}
)CSS" "</style></head><body>" RB_SHELL_SPRITE R"HTML(<div id="view"></div><footer id="foot">RetroBridge</footer>)HTML"
    RB_PAGE_END R"JS(
const WIFI={connected:["Conectado","ok"],connecting:["Conectando","warn"],no_file:["Sin configurar","warn"],
bad_file:["Configuraci\u00f3n inv\u00e1lida","warn"],failed:["Fall\u00f3 la conexi\u00f3n","warn"],no_network:["Sin red","warn"],bad_key:["Clave incorrecta","warn"]};
const STAGE={unidades:"E2",fuentes:"E3",microsd:"E4",wifi:"E5"};
const LATER={unidades:"Montar, expulsar y rebobinar llegan en E2.",fuentes:"Agregar, editar y borrar fuentes llegan en E3.",
microsd:"Subir y borrar archivos llegan en E4.",wifi:"Cambiar la red llega en E5."};
const ERR={400:"Ruta no v\u00e1lida",404:"Carpeta no encontrada",414:"Ruta demasiado larga",
503:"No disponible, reintentando",504:"El servidor no responde",507:"Carpeta con demasiadas subcarpetas para el panel"};
let st=null,err="",timer=0,busy=false,ex=null,seen=false;
function route(){const p=location.hash.slice(1).split("/"),v=STAGE[p[0]]?p[0]:"panel";let src=0,path=[];
if(v==="microsd"){src=1;path=p.slice(1)}else if(v==="fuentes"&&p.length>1){src=parseInt(p[1],10)||0;path=p.slice(2)}
path=path.map(x=>{try{return decodeURIComponent(x)}catch(_){return ""}}).filter(x=>x);return{v,src,path}}
function link(v,parts){return "#"+v+parts.map(x=>"/"+encodeURIComponent(x)).join("")}
function card(lbl,icon,val,cls){const c=el("div","card"),h=el("div","lbl");h.append(ic(icon)," "+lbl);c.append(h,el("div","val "+cls,val));return c}
function wifiWord(s){return WIFI[s.wifi]||[s.wifi,"warn"]}
function kind(n){const m=/\.(atr|xex|cas)$/i.exec(n);return m?m[1].toUpperCase():""}
function drive(d,full){const c=el("div","card drv"+(full?" full":"")+(hi===d.n?" hi":"")),l=el("span","dn");l.append(ic("i-disc"),el("b",null,"D"+d.n+":"));
const v=el("span","dv",d.n===1&&st&&st.d1_menu?(d.present?"Men\u00fa RetroBridge \u00b7 arranca "+d.name+" con A":"Men\u00fa RetroBridge"):d.present?d.name:"Vac\u00eda");if(d.present&&full&&kind(d.name))v.append(" ",el("span","tag",kind(d.name)));
if(d.present&&d.ro)v.append(el("span","ro","solo lectura"));c.append(l,v);return c}
function tapeCard(t){const c=el("div","card drv"+(hi===9?" hi":"")),l=el("span","dn");l.append(ic("i-tape"),el("b",null,"C:"));
const v=el("span","dv",t.mounted?t.name:"Vac\u00eda");if(t.mounted&&t.total>0)v.append(el("span","ro","bloque "+Math.min(t.segment+1,t.total)+"/"+t.total));
v.append(el("span","mot"+(t.motor?" on":""),"MOTOR "+(t.motor?"encendido":"apagado")));
if(!t.plays)v.append(el("span","ro","No se reproduce en este paquete"));c.append(l,v);return c}
function sources(s,links){const c=el("div","card rows");s.sources.forEach((n,i)=>{const r=el("div","row");let w=r;
if(links){const a=el("a","go");a.href=i===0?"#microsd":link("fuentes",[String(i+1)]);r.append(a);w=a}
if(i===0)w.append(ic("i-folder"),el("span",null,n));else{const t=el("div");t.append(el("div",null,n),el("div","lbl","Servidor TNFS"));w.append(ic("i-server"),t)}
c.append(r)});return c}
function signal(r){return r>=-55?["Excelente",4]:r>=-67?["Buena",3]:r>=-75?["Regular",2]:["D\u00e9bil",1]}
function bars(n){const b=el("span","bars");b.setAttribute("aria-hidden","true");for(let i=1;i<=4;i++)b.append(el("i",i<=n?"on":null));return b}
function gb(mb){return (mb/1024).toFixed(1).replace(".",",")+" GB"}
// step 0: first page; +1 / -1: next / previous page. Only the shown page is kept; cur[k] is the cursor of page k
// and off[k] the number of entries before it.
async function explore(src,path,step){const key=src+"|"+path.join("/");
if(step){if(!ex||ex.key!==key||ex.loading||(step>0?!ex.more:ex.page<1))return;ex.loading=true;ex.err="";render()}
else ex={key,entries:[],cur:[""],off:[0],page:0,total:0,more:false,err:"",wait:0,at:0,loading:true};
const e=ex,g=gen,to=e.page+step;let q="/api/dir?src="+src+"&path="+encodeURIComponent("/"+path.join("/"));
if(step>0){const l=e.entries[e.entries.length-1];e.cur[to]=(l.dir?"d:":"f:")+l.name;e.off[to]=e.off[e.page]+e.entries.length}
if(e.cur[to])q+="&after="+encodeURIComponent(e.cur[to]);
waitSince=Date.now();try{const j=await (await get(q)).json();if(g!==gen||ex!==e)return;e.entries=j.entries;e.page=to;e.total=j.total;e.more=j.more;e.err="";e.wait=0}
catch(x){if(g!==gen||ex!==e)return;const m=/^HTTP (\d+)$/.exec(x.message),c=m?m[1]:"";e.err=ERR[c]||x.message;
e.wait=step||/^(400|404|414|507)$/.test(c)?0:c==="504"?10000:2000}
waitSince=0;e.loading=false;e.at=Date.now();render()}
function explorer(root,r,label){const key=r.src+"|"+r.path.join("/");
seen=true;if(!ex||ex.key!==key||(ex.wait&&!ex.loading&&Date.now()-ex.at>=ex.wait))explore(r.src,r.path,0);
const base=r.src===1?["microsd",[]]:["fuentes",[String(r.src)]],e=ex;
const crumbs=el("div","crumbs");const a0=el("a",null,label);a0.href=link(base[0],base[1]);crumbs.append(a0);
r.path.forEach((p,i)=>{crumbs.append(" \u203a ");const a=el("a",null,p);a.href=link(base[0],base[1].concat(r.path.slice(0,i+1)));crumbs.append(a)});
root.append(crumbs);if(r.path.length){const up=el("a","up","\u2191 Subir");up.href=link(base[0],base[1].concat(r.path.slice(0,-1)));root.append(up)}
const c=el("div","card rows");
for(const x of e.entries){const row=el("div","row");
if(x.dir){const a=el("a","go");a.href=link(base[0],base[1].concat(r.path,[x.name]));a.append(ic("i-folder"),el("span","fn",x.name));row.append(a)}
else{const k=kind(x.name);row.append(ic(k==="CAS"?"i-tape":"i-disc"),el("span","fn",x.name),el("span","tag",k));const id=key+"/"+x.name;
if(can()&&k&&(r.src>1||!r.path.length))row.append(btn("Montar en\u2026",!!op,()=>{pick=pick===id?"":id;render()}));c.append(row);if(pick===id)c.append(picker(r,x.name));continue}c.append(row)}
if(!e.entries.length&&!e.loading&&!e.err)c.append(el("p","note","Carpeta vac\u00eda"));if(c.firstChild)root.append(c);
root.append(el("p","note",e.loading?(r.src>1?"Cargando\u2026 una carpeta grande del servidor puede tardar hasta 10 s":"Cargando\u2026"):e.err?e.err:e.entries.length?"P\u00e1gina "+(e.page+1)+" \u00b7 "+(e.off[e.page]+1)+"\u2013"+(e.off[e.page]+e.entries.length)+" de "+e.total:"0 de "+e.total));
if(e.page>0||e.more){const n=el("div","pager"),b=(t,s,ok)=>{const a=el("button",null,t);a.type="button";a.disabled=e.loading||!ok;
a.onclick=()=>{explore(r.src,r.path,s);window.scrollTo(0,0)};n.append(a)};b("\u00ab Anteriores",-1,e.page>0);b("Siguientes \u00bb",1,e.more);root.append(n)}}
const RES={atari_busy:["err","Rechazada: un programa corre en el 65XE (o la descarga termin\u00f3 cuando ya no estaba en el men\u00fa). Apaga y enciende el 65XE con D1 en el men\u00fa y repite. Nada cambi\u00f3."],
atari_unknown:["err","Rechazada: no se sabe qu\u00e9 corre en el 65XE. Apaga y enciende el 65XE con D1 en el men\u00fa y repite. Nada cambi\u00f3."],
tape_in_use:["err","Rechazada: la cinta est\u00e1 sonando (MOTOR encendido). Det\u00e9n la carga en el 65XE. La cinta no se toc\u00f3."],
not_found:["err","No se encontr\u00f3: la imagen ya no est\u00e1 en la carpeta. Recarga la carpeta. Nada cambi\u00f3."],
refused:["err","Rechazada: esa unidad o ese archivo no sirve para esta acci\u00f3n. Nada cambi\u00f3."],
busy:["err","Ocupada: el men\u00fa o una descarga est\u00e1n en curso. Repite en unos segundos. Nada cambi\u00f3."],
no_tape:["err","No hay cinta en C:. Nada cambi\u00f3."],unavailable:["err","No disponible en este paquete. Nada cambi\u00f3."],
failed:["err","Fall\u00f3: no se pudo confirmar. Mira el estado de las unidades: es el que vale."]};
const HERR={409:"Otra orden est\u00e1 en curso: espera su resultado.",413:"Orden demasiado grande.",414:"Ruta demasiado larga.",
422:"Esta orden ya se envi\u00f3 con otros datos: no se hizo nada.",429:"Bloqueado 60 s por intentos fallidos.",503:"No disponible ahora (cola ocupada o sin cinta). Nada cambi\u00f3."};
const GATE={menu:["ok","65XE en el men\u00fa de RetroBridge: se puede montar y desmontar."],off:["ok","65XE apagado: se puede montar y desmontar."],
running:["warn","Un programa corre en el 65XE. Montar, desmontar y la cinta quedan en pausa hasta apagar y encender el 65XE con D1 en el men\u00fa. \u00abVolver al men\u00fa\u00bb no las desbloquea."],
unknown:["warn","No se sabe qu\u00e9 corre en el 65XE (estaba encendido antes que la FujiNet). Las acciones quedan en pausa hasta apagarlo y encenderlo con D1 en el men\u00fa."]};
let wtok="",acts=null,op=null,msg=null,pick="",hi=0,trk=0,ub=null;
function keep(k,v){try{v?sessionStorage.setItem(k,v):sessionStorage.removeItem(k)}catch(_){}}
function saveOp(){keep("rbop",op&&JSON.stringify(op))}
function can(){return !!wtok&&acts===true}
function paused(){return !st||st.atari==="running"||st.atari==="unknown"}
function num(o){return o.n?" Orden n.\u00ba "+o.n.split(".")[1]+".":""}
function btn(t,off,f){const b=el("button",null,t);b.type="button";b.disabled=off;b.onclick=f;return b}
async function actions(){try{acts=(await (await get("/api/op")).json()).actions===true}catch(_){acts=null}render()}
function newRid(){const a=new Uint8Array(16);crypto.getRandomValues(a);return Array.from(a,b=>b.toString(16).padStart(2,"0")).join("")}
function postOp(o){return fetch("/api/op",{method:"POST",cache:"no-store",headers:{"X-RB-Token":tok,"X-RB-Write":wtok,"Content-Type":"application/x-www-form-urlencoded"},body:o.body})}
async function act(f,label,drv){if(op)return;const b=new URLSearchParams(f);b.set("rid",newRid());
const o=op={rid:b.get("rid"),body:b.toString(),label,drv,t:Date.now(),n:""};saveOp();msg=null;pick="";render();
let r=null;try{r=await postOp(o)}catch(_){}
if(op!==o)return;
if(!r||r.status===202){if(r)try{o.n=(await r.json()).ticket;saveOp()}catch(_){}track();return}
const t=await r.text().catch(()=>"");op=null;saveOp();
if(r.status===403&&/token/.test(t)){wtok="";keep("rbwtok","");if(ub)ub.querySelector("input").value="";msg=["err","Token de escritura incorrecto. Las acciones vuelven a quedar bloqueadas."]}
else if(r.status===403){acts=false;msg=["err","Acciones no permitidas por la FujiNet. Nada cambi\u00f3."]}
else msg=["err",HERR[r.status]||"Error HTTP "+r.status+". Nada cambi\u00f3."];render()}
async function track(){clearTimeout(trk);const o=op;if(!o||!tok)return;let j=null,c=0;
try{const r=await fetch("/api/op?rid="+o.rid,{headers:{"X-RB-Token":tok},cache:"no-store"});c=r.status;if(c===200)j=await r.json()}catch(_){}
if(op!==o)return;
if(j&&j.state==="done"){op=null;saveOp();if(j.result==="done"){msg=["ok","Hecho: "+o.label+"."+num(o)];hi=o.drv;setTimeout(()=>{hi=0;render()},5000);poll()}
else msg=RES[j.result]||["err","Resultado: "+j.result+"."];render();return}
if(j&&!o.n){o.n=j.ticket;saveOp()}
if(c===404){if(!o.n&&!o.re){o.re=1;saveOp();postOp(o).then(async r=>{if(op!==o)return;if(r.status===202){try{o.n=(await r.json()).ticket;saveOp()}catch(_){}return}
op=null;saveOp();msg=["err",r.status===403?"Acciones no permitidas o token de escritura incorrecto. Nada cambi\u00f3.":HERR[r.status]||"Error HTTP "+r.status+". Nada cambi\u00f3."];render()}).catch(()=>{})}
else if(!o.n&&Date.now()-o.t<15000){}else{op=null;saveOp();msg=["warn","Resultado ya no disponible (termin\u00f3 hace m\u00e1s de 2 minutos). Mira el estado de las unidades: es el que vale."];render();return}}
render();trk=setTimeout(track,800)}
function ask(h,p,ok){return new Promise(res=>{const bg=el("div","dlg"),c=el("div","card"),row=el("div","act"),no=btn("Cancelar",false,()=>end(false)),yes=btn(ok,false,()=>end(true));
const end=v=>{bg.remove();res(v)};bg.onclick=e=>{if(e.target===bg)end(false)};row.append(no,yes);c.append(el("h3",null,h),el("p",null,p),row);bg.append(c);document.body.append(bg);no.focus()})}
function banner(root){if(op)root.append(el("p","msg warn","Aplicando\u2026 "+op.label+"."+num(op)+(Date.now()-op.t>15000?" Sin respuesta en 15 s: se sigue consultando. No la repitas: la FujiNet no la hace dos veces.":" Si cierras la p\u00e1gina, la orden se sigue consultando.")));
else if(msg)root.append(el("p","msg "+msg[0],msg[1]))}
function unlock(root){if(acts===false){root.append(el("p","msg warn","Acciones apagadas en la FujiNet: falta el archivo retrobridge-diag-escritura.txt en la microSD, o tiene el mismo texto que el token de lectura."));return}
if(!ub){ub=el("div","card ub");const i=el("input"),b=btn("Desbloquear",false,()=>{const t=i.value.trim();if(!t)return;wtok=t;keep("rbwtok",t);msg=null;render()});
i.type="password";i.autocomplete="off";i.placeholder="token de escritura";i.setAttribute("aria-label","Token de escritura");i.onkeydown=e=>{if(e.key==="Enter")b.click()};
ub.append(el("p",null,"Acciones bloqueadas. Para montar, desmontar o rebobinar, escribe el token de escritura (archivo retrobridge-diag-escritura.txt de la microSD)."),i,b)}root.append(ub)}
function drvActs(c,d){if(!can())return;const a=el("div","act");
if(d.n===1){if(!st.d1_menu)a.append(btn("Volver al men\u00fa",!!op,async()=>{if(await ask("\u00bfVolver al men\u00fa?","D1 servir\u00e1 el men\u00fa de RetroBridge. El programa actual sigue hasta que apagues y enciendas el 65XE; hasta entonces las acciones siguen en pausa. D2\u2013D8 y C: se conservan.","Volver al men\u00fa"))act({op:"menu"},"D1 al men\u00fa",1)}))}
else if(d.present)a.append(btn("Desmontar",!!op||paused(),()=>act({op:"unmount",drive:d.n},"desmontar D"+d.n,d.n)));
if(a.firstChild)c.append(a)}
function tapeActs(c,t){if(!can()||!t.mounted||!t.plays)return;const a=el("div","act"),off=!!op||paused();
a.append(btn("Rebobinar",off,()=>act({op:"rewind"},"rebobinar C:",9)),btn("Expulsar",off,async()=>{if(await ask("\u00bfExpulsar C:?","Se saca "+t.name+" de C:. Para volver a usarla hay que montarla otra vez.","Expulsar"))act({op:"eject"},"expulsar C:",9)}));c.append(a)}
function picker(r,name){const k=kind(name),b=el("div","act"),full="/"+r.path.concat([name]).join("/"),off=paused()||!!op;
b.append(el("span","lbl","Montar "+name+" en:"));
if(k==="CAS"){const t=st.tape;if(t&&t.plays)b.append(btn("C: "+(t.mounted?t.name+" \u00b7 se reemplaza":"vac\u00eda"),off,async()=>{const c=st.tape||t;
if(c.mounted&&!await ask("\u00bfMontar "+name+" en C:?","Reemplaza a "+c.name+".","Montar"))return;act({op:"tape",src:r.src,path:full},name+" en C:",9)}));
else b.append(el("span","lbl","C: no se reproduce en este paquete"))}
else for(const d of st.drives){if(k==="XEX"&&d.n!==1)continue;const menu=d.n===1&&st.d1_menu,re=d.present&&!menu;
b.append(btn("D"+d.n+" "+(menu?"men\u00fa \u00b7 arranca con A":re?d.name+" \u00b7 se reemplaza":"vac\u00eda"),off,async()=>{
const c=st.drives[d.n-1]||d,m=d.n===1&&st.d1_menu;
if(m&&!await ask("\u00bfMontar "+name+" en D1?","D1 sigue sirviendo el men\u00fa de RetroBridge. "+name+" queda asignada y arranca al pulsar A en el men\u00fa del 65XE."+(c.present?" Reemplaza a "+c.name+".":""),"Montar"))return;
if(!m&&c.present&&!await ask("\u00bfMontar "+name+" en D"+d.n+"?","Reemplaza a "+c.name+". El 65XE la ver\u00e1 la pr\u00f3xima vez que lea D"+d.n+". Se guarda como el men\u00fa (memoria de unidades).","Montar"))return;
act({op:"mount",drive:d.n,src:r.src,path:full},name+" en D"+d.n,d.n)}))}
if(paused())b.append(el("span","lbl",(GATE[st.atari]||GATE.unknown)[1]));return b}
function render(){const r=route(),v=r.v,root=$("view");root.textContent="";seen=false;
for(const a of nav.querySelectorAll("a[data-v]")){const k=a.dataset.v,off=!st&&!!STAGE[k];
a.classList.toggle("on",k===v);if(off){a.setAttribute("aria-disabled","true");a.title="Sin datos de la FujiNet"}else{a.removeAttribute("aria-disabled");a.removeAttribute("title")}}
const titles={panel:"Panel de control",unidades:"Unidades",fuentes:"Fuentes",microsd:"microSD",wifi:"Wi-Fi"};
root.append(el("h1",null,titles[v]));banner(root);
if(!st){ex=null;root.append(el("p","note",err||"Cargando\u2026"));$("foot").textContent="RetroBridge";return}
const s=st;
if(v==="panel"){const g=el("div","grid"),w=wifiWord(s);
g.append(card("Wi-Fi","i-wifi",w[0],w[1]),card("microSD","i-folder",s.sd?"Disponible":"No disponible",s.sd?"ok":"err"));root.append(g);
root.append(el("h2",null,"Unidades virtuales"));const d=el("div","grid");for(const x of s.drives)d.append(drive(x,false));root.append(d);
if("tape"in s){root.append(el("h2",null,"Cinta C:"));root.append(tapeCard(s.tape))}
root.append(el("h2",null,"Fuentes disponibles"));root.append(sources(s,false))}
else{if(v==="unidades"){if(can()){const g=GATE[s.atari]||GATE.unknown;root.append(el("p","msg "+g[0],g[1]))}else unlock(root)}
else root.append(el("p","note",(can()&&v!=="wifi"?"":"Solo lectura. ")+LATER[v]));
if(v==="unidades"){const d=el("div","grid");for(const x of s.drives){const c=drive(x,true);drvActs(c,x);d.append(c)}root.append(d);if("tape"in s){root.append(el("h2",null,"Cinta C:"));const c=tapeCard(s.tape);tapeActs(c,s.tape);root.append(c)}}
if(v==="fuentes"){if(!r.src)root.append(sources(s,true));
else if(r.src<2||r.src>s.sources.length)root.append(el("p","note","Esa fuente no existe"));
else explorer(root,r,s.sources[r.src-1])}
if(v==="microsd"){const g=el("div","grid");g.append(card("Estado","i-folder",s.sd?"Disponible":"No disponible",s.sd?"ok":"err"));
if(s.sd&&s.sd_mb)g.append(card("Capacidad","i-folder",gb(s.sd_mb),""));root.append(g);
if(s.sd){root.append(el("h2",null,"Archivos"));explorer(root,r,"SD")}}
if(v==="wifi"){const w=wifiWord(s),g=el("div","grid");g.append(card("Estado","i-wifi",w[0],w[1]));
const c=card("Se\u00f1al","i-wifi","rssi"in s?signal(s.rssi)[0]+" \u00b7 "+s.rssi+" dBm":"Sin dato","");
if("rssi"in s)c.lastChild.prepend(bars(signal(s.rssi)[1])," ");g.append(c);root.append(g);
root.append(el("p","note","El nombre de la red, la IP y la MAC no se muestran."))}}
$("foot").textContent="RetroBridge \u00b7 "+s.package+" \u00b7 "+s.version;if(!seen)ex=null}
async function poll(){clearTimeout(timer);if(!tok||busy)return;const g=gen;busy=true;let j=null,x=null;
try{j=await (await get("/api/state")).json()}catch(e){x=e}finally{busy=false}
if(g!==gen){if(tok)poll();return}if(!tok)return;
if(x){st=null;err=x.message==="HTTP 503"?"Estado no disponible, reintentando":x.message}else{st=j;err=""}
render();if(!document.hidden)timer=setTimeout(poll,2000)}
function start(){try{wtok=sessionStorage.getItem("rbwtok")||"";op=JSON.parse(sessionStorage.getItem("rbop")||"null")}catch(_){op=null}st=null;err="";ex=null;render();poll();actions();if(op)track()}
function wake(){poll()}
window.addEventListener("hashchange",render);
)JS" RB_SHELL_JS "</script></body></html>\n";

// ---- /logs : the log viewer of E0, in the shell ---------------------------------------------------------------
constexpr const char kLogs[] = RB_PAGE_HEAD("RetroBridge registros") RB_SHELL_CSS R"CSS(
.bar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin-bottom:8px}.bar button{font:inherit;cursor:pointer}
#cats label{white-space:nowrap;margin-right:10px}#st{color:var(--mut);font-size:13px;margin:8px 0}
pre{margin:0;padding:8px 0;font:12px/1.45 ui-monospace,Consolas,monospace;white-space:pre-wrap;word-break:break-all}
.E{color:var(--err)}.W{color:var(--warn)}.gap{color:var(--acc)}
.top{position:sticky;top:48px;z-index:4;background:#fff;margin:-16px -20px 0;padding:16px 20px 0;border-bottom:1px solid var(--line)}
@media (max-width:767px){.top{margin:-12px -12px 0;padding:12px 12px 0}}
)CSS" "</style></head><body>" RB_SHELL_SPRITE R"HTML(<div class="top"><h1>Registros</h1>
<p class="note">Los registros viven solo en la RAM de la FujiNet y desaparecen al reiniciar. Sin copia en la microSD.
Solo lectura: esta p&aacute;gina no env&iacute;a &oacute;rdenes. La clave Wi-Fi, el nombre de la red, las MAC y las IP salen ocultas.</p>
<div class="bar"><button id="pause" type="button">Pausar</button><button id="exp" type="button">Exportar .txt</button>
<label><input id="follow" type="checkbox" checked> seguir</label><span id="msg" class="err"></span></div>
<div id="cats"></div><div id="st">sin conectar</div></div><pre id="out"></pre>)HTML"
    RB_PAGE_END R"JS(
const CATS=[["arranque","Arranque",e=>/^retrobridge:|reset reason|boot|arranque|app_main/i.test(e.x)],
["sio","SIO",e=>/^rb_sio_line:|^rb_menu_sio:|\bSIO\b/i.test(e.x)],["uart","UART2",e=>/uart/i.test(e.x)],
["datain","DATA IN",e=>/^data_in:|DATA.?IN/i.test(e.x)],["err","Errores",e=>e.l==="E"||e.l==="W"],
["cas","Casetera",e=>/^cassette:|\.cas\b|cinta|tape|motor/i.test(e.x)],["red","Wi-Fi/TNFS",e=>/^rb_wifi:|wi-?fi|tnfs/i.test(e.x)],
["otros","Otros",e=>!CATS.slice(0,7).some(c=>c[2](e))]];
const on={};let next=0,all=[],paused=false,timer=0,stat="",busy=false;
for(const [k,n] of CATS){on[k]=true;const l=document.createElement("label"),c=document.createElement("input");
c.type="checkbox";c.checked=true;c.onchange=()=>{on[k]=c.checked;redraw()};l.append(c," "+n);$("cats").append(l)}
const shown=e=>e.gap||CATS.some(([k,,f])=>on[k]&&f(e));
const fmt=e=>e.gap?e.gap:"["+(e.t/1e6).toFixed(3).padStart(10)+" s] "+e.l+" "+e.x;
function row(e){const s=document.createElement("span");s.className=e.gap?"gap":e.l;s.textContent=fmt(e)+"\n";e.el=s;return s}
function add(e){const last=all[all.length-1];if(e.l==="+"&&last&&!last.gap){last.x+=e.x;if(last.el)last.el.textContent=fmt(last)+"\n";return}
all.push(e);if(all.length>8000)for(const o of all.splice(0,1000))if(o.el)o.el.remove();if(shown(e))$("out").append(row(e))}
function redraw(){const o=$("out");o.textContent="";const f=document.createDocumentFragment();for(const e of all)if(shown(e))f.append(row(e));o.append(f)}
async function poll(){clearTimeout(timer);if(paused||!tok||busy)return;const g=gen;busy=true;let t="",x=null;
try{t=await (await get("/api/logs?since="+next)).text()}catch(e){x=e}finally{busy=false}
if(g!==gen){if(tok)poll();return}if(!tok)return;let more=false;
if(x){$("msg").textContent=x.message;if(/Bloqueado/.test(x.message)){if(!document.hidden)timer=setTimeout(poll,60000);return}}
else{const ls=t.split("\n");const h=ls.shift()||"";
const m=/next=(\d+).*lost=(\d+)/.exec(h);if(m){if(+m[2]>0)add({gap:"--- "+m[2]+" l\u00edneas perdidas (b\u00fafer lleno) ---"});next=+m[1]}
let n=0;for(const l of ls){if(!l)continue;const p=l.split("\t");if(p.length<4)continue;add({s:+p[0],t:+p[1],l:p[2],x:p.slice(3).join("\t")});n++}
more=n>=32;$("msg").textContent="";if($("follow").checked)window.scrollTo(0,document.body.scrollHeight)}
if(!document.hidden)timer=setTimeout(poll,more?50:1500)}
async function status(){if(!tok)return;try{const s=await (await get("/api/status")).json();
stat="encendida "+(s.uptime_ms/1000).toFixed(0)+" s \u00b7 Wi-Fi "+s.wifi+" \u00b7 b\u00fafer "+(s.next-s.oldest)+"/"+s.capacity+
" \u00b7 descartadas "+s.dropped+" \u00b7 cortadas "+s.truncated+" \u00b7 captura m\u00e1x "+s.max_capture_us+" \u00b5s ("+s.captures+" l\u00edneas) \u00b7 tarea SIO m\u00e1x "+
s.sio_max_capture_us+" \u00b5s ("+s.sio_captures+") \u00b7 cerrojo retenido m\u00e1x "+s.lock_hold_max_us+" \u00b5s, espera m\u00e1x "+s.lock_wait_max_us+
" \u00b5s \u00b7 RAM libre "+s.heap_free+" B (m\u00edn "+s.heap_min+")"+(s.http_stack_free_min?" \u00b7 pila HTTP libre m\u00edn "+s.http_stack_free_min+" B":"");$("st").textContent=stat}catch(_){}}
$("pause").onclick=()=>{paused=!paused;$("pause").textContent=paused?"Seguir":"Pausar";if(!paused)poll()};
$("exp").onclick=()=>{const head="# RetroBridge registros, exportado "+new Date().toISOString()+"\n# "+(stat||"sin estado")+"\n";
const b=new Blob([head+all.map(fmt).join("\n")+"\n"],{type:"text/plain"});const a=document.createElement("a");
a.href=URL.createObjectURL(b);a.download="retrobridge-registros-"+new Date().toISOString().replace(/[:.]/g,"-")+".txt";a.click();URL.revokeObjectURL(a.href)};
let started=false;
function start(){for(const a of nav.querySelectorAll("a[data-v]"))a.classList.toggle("on",a.dataset.v==="logs");next=0;all=[];redraw();poll();status();if(!started){started=true;setInterval(status,5000)}}
function wake(){poll()}
)JS" RB_SHELL_JS "</script></body></html>\n";

#undef RB_PAGE_HEAD
#undef RB_SHELL_CSS
#undef RB_SHELL_SPRITE
#undef RB_SHELL_JS
#undef RB_PAGE_END

}  // namespace

const char* logsPage() noexcept { return kLogs; }
const char* panelPage() noexcept { return kPanel; }

}  // namespace rb::diag
