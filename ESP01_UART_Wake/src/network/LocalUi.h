#pragma once
#include <Arduino.h>

static const char FUMETRIX_LOCAL_CSS[] PROGMEM = R"CSS(
:root{color-scheme:dark;--bg:#11191c;--card:#1a272b;--text:#eaf2f1;--muted:#b0c2c3;--line:#354549;--accent:#7bd8c3}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font:16px/1.5 system-ui,sans-serif}
main{max-width:42rem;margin:0 auto;padding:2rem 1rem}header{display:flex;align-items:center;justify-content:space-between;gap:1rem;margin-bottom:1.5rem}
h1,h2,p{margin:0}h1{font-size:1.65rem;line-height:1.15}h2{font-size:1.05rem;margin-bottom:.75rem}
a{color:var(--accent)}section{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:1rem;margin-top:.9rem}
p{color:var(--muted)}label{display:block;margin:.8rem 0 .3rem}input,button{font:inherit;color:inherit;border:1px solid var(--line);border-radius:8px}
input{width:100%;background:var(--bg);padding:.65rem .75rem}button{padding:.55rem .8rem;background:#25383e;cursor:pointer}button:disabled{opacity:.6;cursor:wait}
:focus-visible{outline:2px solid var(--accent);outline-offset:3px}
.primary{background:var(--accent);color:#102620;border-color:var(--accent);font-weight:650;margin-top:1rem}
.actions{display:flex;flex-wrap:wrap;gap:.5rem}dl{display:grid;grid-template-columns:auto 1fr;gap:.35rem 1rem;margin:.6rem 0 0}
dd{margin:0;overflow-wrap:anywhere}dt{color:var(--muted)}pre{white-space:pre-wrap;overflow-wrap:anywhere;color:var(--muted);font:.82rem/1.55 ui-monospace,monospace}
summary{cursor:pointer;color:var(--muted);margin-top:.8rem}.feedback{margin-top:.7rem;min-height:1.5em}
@media(max-width:430px){main{padding:1.4rem .85rem}header{align-items:start}header a{font-size:.9rem}}
)CSS";

static const char FUMETRIX_WIFI_PAGE[] PROGMEM = R"HTML(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Fumetrix Wi-Fi setup</title><link rel="stylesheet" href="/local.css"></head>
<body><main><header><h1>Wi-Fi setup</h1><a href="/">Device controls</a></header>
<section aria-labelledby="connection"><h2 id="connection">Connection</h2>
<p id="message" role="status">Checking Wi-Fi…</p>
<dl><dt>Status</dt><dd id="state">—</dd><dt>Network</dt><dd id="network">—</dd><dt>ESP IP</dt><dd id="ip">—</dd><dt>Setup hotspot</dt><dd id="ap">—</dd></dl></section>
<section aria-labelledby="join"><h2 id="join">Join a network</h2><p>Use 2.4 GHz Wi-Fi. Leave the password blank for an open network.</p>
<form id="setup" action="/wifi-save" method="post">
<label for="ssid">Wi-Fi name</label><input id="ssid" name="ssid" required maxlength="32" autocomplete="off">
<label for="password">Wi-Fi password</label><input id="password" name="password" type="password" maxlength="64" autocomplete="new-password">
<input id="token" name="token" type="hidden"><button class="primary" id="connect" disabled>Connect</button></form>
<p class="feedback" id="feedback" role="status"></p></section>
</main><script>
const el=id=>document.getElementById(id);
let busy=false,online=false,attempting=false,holdUntil=0;
function canSubmit(){el('connect').disabled=busy||!online||attempting;}
async function update(){
  if(!busy){
    try{
      const r=await fetch('/wifi-info',{cache:'no-store'});
      if(!r.ok)throw Error();
      const data=await r.json();
      online=true;
      const wasAttempting=attempting;
      attempting=data.trying||Date.now()<holdUntil;
      el('token').value=data.token;
      for(const k of ['state','network','ip','ap'])el(k).textContent=data[k]||'—';
      el('message').textContent=data.message;
      if(wasAttempting&&!attempting)el('feedback').textContent='';
    }catch(e){
      online=false;
      el('message').textContent='Connection interrupted. Rejoin Fumetrix-Wake if needed.';
    }
    canSubmit();
  }
  setTimeout(update,1800);
}
el('setup').addEventListener('submit',async event=>{
  event.preventDefault();
  if(el('connect').disabled)return;
  busy=true;canSubmit();
  try{
    const r=await fetch('/wifi-save',{method:'POST',body:new URLSearchParams(new FormData(event.target))});
    el('feedback').textContent=await r.text();
    if(r.ok){attempting=true;holdUntil=Date.now()+1500;el('password').value='';}
  }catch(e){
    online=false;
    el('feedback').textContent='Connection interrupted. Rejoin Fumetrix-Wake to see the result.';
  }finally{busy=false;canSubmit();}
});
update();
</script></body></html>
)HTML";

static const char FUMETRIX_CONTROLS_PAGE[] PROGMEM = R"HTML(
<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Fumetrix device controls</title><link rel="stylesheet" href="/local.css"></head>
<body><main><header><h1>Fumetrix</h1><a href="/wifi">Wi-Fi setup</a></header>
<section aria-labelledby="status-title"><h2 id="status-title">Device status</h2>
<dl><dt>Arduino</dt><dd id="arduino">—</dd><dt>Mode</dt><dd id="mode">—</dd><dt>Temperature</dt><dd id="temp">—</dd>
<dt>Humidity</dt><dd id="humidity">—</dd><dt>Internet bridge</dt><dd id="internet">—</dd></dl>
<details><summary>Full status</summary><pre id="detail">Checking device…</pre></details></section>
<section aria-labelledby="actions-title"><h2 id="actions-title">Controls</h2><div class="actions">
<button data-action="wake">Wake</button><button data-action="sleep">Sleep</button>
<button data-action="mode?value=AUTO">Auto</button><button data-action="mode?value=MAINTENANCE">Maintenance</button>
<button data-action="fan/on">Fan on</button><button data-action="fan/off">Fan off</button></div>
<p class="feedback" id="result" role="status"></p></section></main>
<script>
const el=id=>document.getElementById(id);
const buttons=document.querySelectorAll('[data-action]');
let busy=false;
async function update(){
  if(!busy){
    try{
      const r=await fetch('/status',{cache:'no-store'});
      if(!r.ok)throw Error();
      const text=await r.text();
      el('detail').textContent=text;
      const lines=text.split('\n');
      for(const [id,key] of Object.entries({arduino:'Arduino',mode:'Mode',temp:'Temperature',humidity:'Humidity',internet:'Internet bridge'})){
        const prefix=key+': ';
        const line=lines.find(value=>value.startsWith(prefix));
        el(id).textContent=line?line.slice(prefix.length):'—';
      }
    }catch(e){
      el('detail').textContent='Device not reachable.';
      for(const id of ['arduino','mode','temp','humidity','internet'])el(id).textContent='—';
    }
  }
  setTimeout(update,2000);
}
for(const button of buttons)button.addEventListener('click',async()=>{
  if(busy)return;
  busy=true;
  for(const item of buttons)item.disabled=true;
  try{el('result').textContent=await(await fetch('/'+button.dataset.action,{method:'POST'})).text();}
  catch(e){el('result').textContent='Request interrupted. Check device status before retrying.';}
  finally{busy=false;for(const item of buttons)item.disabled=false;}
});
update();
</script></body></html>
)HTML";
