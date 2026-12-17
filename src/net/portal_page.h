#pragma once
// The setup page served on the hotspot. Self-contained: no internet there.
#include <Arduino.h>

static const char kPortalPage[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MiniLinux setup</title>
<style>
:root{--bg:#0d1117;--card:#161b22;--line:#30363d;--fg:#e6edf3;--dim:#8b949e;--ok:#3fb950;--err:#f85149;--acc:#58a6ff;--mono:ui-monospace,Menlo,Consolas,monospace}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:440px;margin:0 auto;padding:28px 16px 48px}
h1{font:600 22px var(--mono);margin:0 0 4px}h1 b{color:var(--ok);font-weight:600}h1 i{color:var(--acc);font-style:normal}
.sub{color:var(--dim);margin:0 0 20px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;margin-bottom:16px}
h2{font-size:16px;margin:0 0 12px;display:flex;justify-content:space-between;align-items:center;gap:8px}
.net{display:flex;width:100%;align-items:center;gap:12px;padding:12px;margin:0 0 6px;background:none;border:1px solid var(--line);border-radius:8px;color:inherit;font:inherit;text-align:left;cursor:pointer}
.net:hover{border-color:var(--dim)}.net.sel{border-color:var(--acc);background:rgba(88,166,255,.08)}
.net .n{flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.net .lock{color:var(--dim);font-size:13px}
.bars{display:inline-flex;gap:2px;align-items:flex-end;height:14px}.bars i{width:3px;background:var(--line);border-radius:1px}.bars i.on{background:var(--fg)}
label{display:block;font-size:14px;color:var(--dim);margin:14px 0 4px}
input{width:100%;padding:12px;border-radius:8px;border:1px solid var(--line);background:var(--bg);color:var(--fg);font:inherit}
input:focus{outline:2px solid var(--acc);outline-offset:-1px}input:disabled{opacity:.5}
.go{width:100%;margin-top:16px;padding:12px;border:0;border-radius:8px;background:var(--ok);color:#04130a;font:600 16px system-ui,sans-serif;cursor:pointer}
.go:disabled{opacity:.5;cursor:default}
.link{background:none;border:0;color:var(--acc);font:inherit;font-size:14px;cursor:pointer;padding:4px}
.msg{margin:12px 0 0;font-size:14px;min-height:1.5em}.err{color:var(--err)}
.hint{color:var(--dim);font-size:14px;margin:0}
.ip{font:600 30px var(--mono);color:var(--ok);margin:2px 0 14px;word-break:break-all}
.cmd{display:flex;gap:8px;align-items:stretch}
pre{flex:1;background:var(--bg);border:1px solid var(--line);border-radius:8px;padding:12px;margin:0;font:15px var(--mono);overflow-x:auto}
.copy{border:1px solid var(--line);background:none;color:var(--fg);border-radius:8px;padding:0 12px;font:inherit;font-size:14px;cursor:pointer}
.spin{display:inline-block;width:14px;height:14px;border:2px solid var(--line);border-top-color:var(--acc);border-radius:50%;animation:s 1s linear infinite;vertical-align:-2px;margin-right:8px}
@keyframes s{to{transform:rotate(1turn)}}
[hidden]{display:none!important}
</style></head><body><main>
<h1><b>root@minilinux</b>:<i>~</i>#</h1>
<p class="sub">Connect your board to your Wi-Fi.</p>

<section class="card" id="pick">
  <h2>Choose your Wi-Fi <button class="link" id="rescan" type="button">Rescan</button></h2>
  <div id="list"></div>
  <form id="f">
    <label for="ssid">Network name</label>
    <input id="ssid" maxlength="32" autocomplete="off" autocapitalize="off" spellcheck="false" required>
    <label for="pass">Password</label>
    <input id="pass" type="password" maxlength="63" autocomplete="current-password">
    <button class="go" id="go">Connect</button>
    <p class="msg" id="msg" role="status"></p>
  </form>
</section>

<section class="card" id="done" hidden>
  <h2>Connected to <span id="dssid"></span></h2>
  <p class="hint">Your board's IP address</p>
  <div class="ip" id="ip"></div>
  <p class="hint" style="margin-bottom:6px">On your laptop, open a terminal and run:</p>
  <div class="cmd"><pre id="cmd"></pre><button class="copy" id="copy" type="button">Copy</button></div>
  <p class="hint" style="margin-top:12px" id="pwrow">Password: <b id="pw" style="font-family:var(--mono);color:var(--fg)"></b> (change it after logging in with <b>passwd</b>)</p>
  <p class="hint" style="margin-top:12px">Or use <b id="alt"></b>. Write these down: this setup hotspot turns off in a few minutes, and your device goes back to its normal Wi-Fi.</p>
  <button class="go" id="fin" type="button">Done, turn off the setup hotspot</button>
</section>
</main>
<script>
const $=id=>document.getElementById(id);
const wait=ms=>new Promise(r=>setTimeout(r,ms));
function msg(text,{err=false,spin=false}={}){const m=$('msg');m.className='msg'+(err?' err':'');m.textContent=text;if(spin)m.insertAdjacentHTML('afterbegin','<span class="spin"></span>')}
function note(html){$('list').innerHTML='<p class="hint" style="margin-bottom:8px">'+html+'</p>'}
function bars(r){const l=r>-55?4:r>-67?3:r>-78?2:1;let h='';for(let i=1;i<=4;i++)h+='<i class="'+(i<=l?'on':'')+'" style="height:'+(i*3+2)+'px"></i>';return '<span class="bars" title="Signal '+l+' of 4">'+h+'</span>'}

async function scan(refresh){
  note('<span class="spin"></span>Looking for networks…');
  for(let i=0;i<25;i++){
    try{const j=await (await fetch('/scan'+(refresh&&!i?'?refresh=1':''))).json();
      if(!j.scanning){show(j.networks);return}}catch(e){}
    await wait(1000);
  }
  note('No networks found. Type the name below.');
}
function show(nets){
  if(!nets.length){note('No networks found. Type the name below.');return}
  const L=$('list');L.innerHTML='';
  for(const n of nets){
    const b=document.createElement('button');b.type='button';b.className='net';
    b.innerHTML=bars(n.rssi)+'<span class="n"></span>'+(n.open?'<span class="lock">open</span>':'<span class="lock">&#128274;</span>');
    b.querySelector('.n').textContent=n.ssid;
    b.onclick=()=>{document.querySelectorAll('.net').forEach(x=>x.classList.remove('sel'));b.classList.add('sel');
      $('ssid').value=n.ssid;$('pass').value='';$('pass').disabled=n.open;
      $('pass').placeholder=n.open?'Open network, no password':'';msg('');if(!n.open)$('pass').focus()};
    L.appendChild(b);
  }
}
$('rescan').onclick=()=>scan(true);
$('ssid').oninput=()=>{$('pass').disabled=false;$('pass').placeholder='';document.querySelectorAll('.net').forEach(x=>x.classList.remove('sel'))};

$('f').onsubmit=async e=>{
  e.preventDefault();
  const ssid=$('ssid').value.trim(),pass=$('pass').disabled?'':$('pass').value;
  if(pass&&pass.length<8){msg('Wi-Fi passwords are at least 8 characters.',{err:true});return}
  $('go').disabled=true;
  msg('Connecting to '+ssid+'… If your device leaves this setup Wi-Fi, join it again to see the result.',{spin:true});
  try{const j=await (await fetch('/connect',{method:'POST',body:new URLSearchParams({ssid,pass})})).json();
    if(!j.ok){fail(j.error);return}}
  catch(e){fail('Lost contact with the board. Join the setup Wi-Fi again and retry.');return}
  poll();
};
function fail(text){$('go').disabled=false;msg(text||'Could not connect.',{err:true})}
async function poll(){
  for(;;){
    await wait(1000);
    try{const j=await (await fetch('/status')).json();
      if(j.state==='connected'&&j.ip){done(j);return}
      if(j.state==='failed'){fail('Could not connect to '+j.ssid+': '+j.error+'.');return}
    }catch(e){} // the hotspot can blink while the board joins your Wi-Fi; keep trying
  }
}
function done(j){
  $('pick').hidden=true;$('done').hidden=false;
  $('dssid').textContent=j.ssid;$('ip').textContent=j.ip;
  $('cmd').textContent='ssh '+j.user+'@'+j.ip;
  $('pw').textContent=j.pass||'';$('pwrow').hidden=!j.pass;$('alt').textContent='ssh '+j.user+'@'+j.host;
}
$('copy').onclick=()=>{const t=$('cmd').textContent;
  (navigator.clipboard?navigator.clipboard.writeText(t):Promise.reject()).then(()=>$('copy').textContent='Copied',
   ()=>{const r=document.createRange();r.selectNodeContents($('cmd'));const s=getSelection();s.removeAllRanges();s.addRange(r)})};
$('fin').onclick=async()=>{try{await fetch('/done',{method:'POST'})}catch(e){}
  $('done').innerHTML='<h2>All set</h2><p class="hint">The setup hotspot is turning off. You can close this page.</p>'};

(async()=>{ // already connected (e.g. page reopened)? show the result straight away
  try{const j=await (await fetch('/status')).json();if(j.state==='connected'&&j.ip){done(j);return}
    if(j.state==='connecting'&&j.ssid){$('ssid').value=j.ssid;$('go').disabled=true;msg('Connecting to '+j.ssid+'…',{spin:true});poll()}}catch(e){}
  scan(false);
})();
</script></body></html>
)HTML";
