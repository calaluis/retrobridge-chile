#include "rb/diag/diag_api.hpp"

namespace rb::diag {

namespace {

// The panel. Its script only reads: GET /api/logs, /api/status and /api/state with the token the person types (kept in
// sessionStorage, gone when the tab closes). Lines are shown with textContent, never as HTML.
constexpr const char kPage[] = R"HTML(<!doctype html>
<html lang="es"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>RetroBridge registros</title>
<style>
:root{--bg:#f6f6f4;--fg:#1d1d1b;--mut:#6b6b66;--card:#fff;--line:#ddd;--err:#b3261e;--warn:#8a5a00;--acc:#1f5fbf}
@media (prefers-color-scheme:dark){:root{--bg:#161615;--fg:#e8e8e4;--mut:#9a9a94;--card:#20201e;--line:#333;--err:#ff8a80;--warn:#ffc666;--acc:#8ab4ff}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:14px system-ui,sans-serif}
header,section{padding:10px 16px}header{display:flex;flex-wrap:wrap;gap:8px;align-items:center;border-bottom:1px solid var(--line)}
h1{font-size:16px;margin:0 12px 0 0}.note{background:var(--card);border:1px solid var(--line);border-radius:6px;padding:8px 12px;color:var(--mut)}
label{white-space:nowrap;margin-right:10px}input[type=password]{width:14em}button{cursor:pointer}
#st{color:var(--mut);font-size:13px}#msg{color:var(--err)}
pre{margin:0;padding:8px 16px;font:12px/1.45 ui-monospace,Consolas,monospace;white-space:pre-wrap;word-break:break-all}
.E{color:var(--err)}.W{color:var(--warn)}.gap{color:var(--acc)}
</style></head><body>
<header><h1>RetroBridge · registros</h1>
<input id="tok" type="password" placeholder="token" autocomplete="off"><button id="go">Conectar</button>
<button id="pause">Pausar</button><button id="exp">Exportar .txt</button><label><input id="follow" type="checkbox" checked> seguir</label>
<span id="msg"></span></header>
<section class="note">Los registros viven solo en la RAM de la FujiNet y desaparecen al reiniciar. Sin copia en la microSD.
Solo lectura: esta página no envía órdenes. La clave Wi-Fi, el nombre de la red, las MAC y las IP salen ocultas.</section>
<section id="estado"><b>Estado</b> <span id="pst">sin datos</span><div id="pdr"></div><div id="pcs"></div></section>
<section id="cats"></section><section id="st">sin conectar</section>
<pre id="out"></pre>
<script>
"use strict";
const $=id=>document.getElementById(id);
const CATS=[["arranque","Arranque",e=>/^retrobridge:|reset reason|boot|arranque|app_main/i.test(e.x)],
["sio","SIO",e=>/^rb_sio_line:|^rb_menu_sio:|\bSIO\b/i.test(e.x)],["uart","UART2",e=>/uart/i.test(e.x)],
["datain","DATA IN",e=>/^data_in:|DATA.?IN/i.test(e.x)],["err","Errores",e=>e.l==="E"||e.l==="W"],
["cas","Casetera",e=>/^cassette:|\.cas\b|cinta|tape|motor/i.test(e.x)],["red","Wi-Fi/TNFS",e=>/^rb_wifi:|wi-?fi|tnfs/i.test(e.x)],
["otros","Otros",e=>!CATS.slice(0,7).some(c=>c[2](e))]];
const on={};let tok="",next=0,all=[],paused=false,timer=0,stat="";
try{tok=sessionStorage.getItem("rbtok")||""}catch(_){}
$("tok").value=tok;
for(const [k,n] of CATS){on[k]=true;const l=document.createElement("label"),c=document.createElement("input");
c.type="checkbox";c.checked=true;c.onchange=()=>{on[k]=c.checked;redraw()};l.append(c," "+n);$("cats").append(l)}
const shown=e=>e.gap||CATS.some(([k,,f])=>on[k]&&f(e));
const fmt=e=>e.gap?e.gap:"["+(e.t/1e6).toFixed(3).padStart(10)+" s] "+e.l+" "+e.x;
function row(e){const s=document.createElement("span");s.className=e.gap?"gap":e.l;s.textContent=fmt(e)+"\n";e.el=s;return s}
function add(e){const last=all[all.length-1];if(e.l==="+"&&last&&!last.gap){last.x+=e.x;if(last.el)last.el.textContent=fmt(last)+"\n";return}
all.push(e);if(all.length>8000)all.splice(0,1000);if(shown(e))$("out").append(row(e))}
function redraw(){const o=$("out");o.textContent="";const f=document.createDocumentFragment();for(const e of all)if(shown(e))f.append(row(e));o.append(f)}
async function get(path){const r=await fetch(path,{headers:{"X-RB-Token":tok},cache:"no-store"});
if(r.status===401)throw new Error("token incorrecto");if(r.status===429)throw new Error("bloqueado 60 s por tokens incorrectos");
if(!r.ok)throw new Error("HTTP "+r.status);return r}
async function poll(){clearTimeout(timer);if(paused||!tok)return;let more=false;
try{const t=await (await get("/api/logs?since="+next)).text();const ls=t.split("\n");const h=ls.shift()||"";
const m=/next=(\d+).*lost=(\d+)/.exec(h);if(m){if(+m[2]>0)add({gap:"--- "+m[2]+" líneas perdidas (búfer lleno) ---"});next=+m[1]}
let n=0;for(const l of ls){if(!l)continue;const p=l.split("\t");if(p.length<4)continue;add({s:+p[0],t:+p[1],l:p[2],x:p.slice(3).join("\t")});n++}
more=n>=32;$("msg").textContent="";if($("follow").checked)window.scrollTo(0,document.body.scrollHeight)}
catch(e){$("msg").textContent=e.message;if(/token|bloqueado/.test(e.message))return}
timer=setTimeout(poll,more?50:1500)}
async function status(){if(!tok)return;try{const s=await (await get("/api/status")).json();
stat="encendida "+(s.uptime_ms/1000).toFixed(0)+" s · Wi-Fi "+s.wifi+" · búfer "+(s.next-s.oldest)+"/"+s.capacity+
" · descartadas "+s.dropped+" · cortadas "+s.truncated+" · captura máx "+s.max_capture_us+" µs ("+s.captures+" líneas) · tarea SIO máx "+
s.sio_max_capture_us+" µs ("+s.sio_captures+") · cerrojo retenido máx "+s.lock_hold_max_us+" µs, espera máx "+s.lock_wait_max_us+
" µs · RAM libre "+s.heap_free+" B (mín "+s.heap_min+")";$("st").textContent=stat}catch(_){}}
$("go").onclick=()=>{tok=$("tok").value.trim();try{sessionStorage.setItem("rbtok",tok)}catch(_){}next=0;all=[];redraw();poll();status();state()};
$("pause").onclick=()=>{paused=!paused;$("pause").textContent=paused?"Seguir":"Pausar";if(!paused)poll()};
$("exp").onclick=()=>{const head="# RetroBridge registros, exportado "+new Date().toISOString()+"\n# "+(stat||"sin estado")+"\n";
const b=new Blob([head+all.map(fmt).join("\n")+"\n"],{type:"text/plain"});const a=document.createElement("a");
a.href=URL.createObjectURL(b);a.download="retrobridge-registros-"+new Date().toISOString().replace(/[:.]/g,"-")+".txt";a.click();URL.revokeObjectURL(a.href)};
function txt(t,c){const e=document.createElement(c||"div");e.textContent=t;return e}
async function state(){if(!tok)return;try{const s=await (await get("/api/state")).json();
$("pst").textContent=s.package+" "+s.version+" · Wi-Fi "+s.wifi+" · microSD "+(s.sd?"sí":"no")+" · fuentes: "+s.sources.join(", ");
const d=$("pdr");d.textContent="";for(const u of s.drives)d.append(txt("D"+u.n+": "+(u.present?u.name+(u.ro?" (solo lectura)":""):"vacía")));
const c=$("pcs");c.textContent="";if("tape"in s){const t=s.tape;c.append(txt("C: "+(t.mounted?t.name+" · bloque "+t.segment+"/"+t.total:"sin cinta")))}}
catch(e){$("pst").textContent="sin datos ("+e.message+")";$("pdr").textContent="";$("pcs").textContent=""}}
setInterval(status,5000);setInterval(state,2000);if(tok){poll();status();state()}
</script></body></html>
)HTML";

}  // namespace

const char* logsPage() noexcept { return kPage; }

}  // namespace rb::diag
