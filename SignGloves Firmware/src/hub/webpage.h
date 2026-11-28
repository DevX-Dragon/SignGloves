#pragma once
#include <pgmspace.h>
static const char INDEX_HTML[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>SignGloves</title>
<style>
:root{--bg:#0f1318;--card:#181e26;--fg:#e8edf2;--mut:#8b97a5;--ac:#4cc2ff;--ok:#4ade80;--bad:#f87171;--line:#2a323d}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:15px system-ui,sans-serif}
header{padding:12px 16px;border-bottom:1px solid var(--line);display:flex;gap:10px;align-items:center;flex-wrap:wrap}
h1{font-size:18px;margin:0 auto 0 0}main{max-width:900px;margin:auto;padding:12px;display:grid;gap:12px}
section{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:14px}
h2{font-size:13px;letter-spacing:.06em;text-transform:uppercase;color:var(--mut);margin:0 0 10px}
.chip{padding:3px 9px;border-radius:99px;border:1px solid var(--line);font-size:12px;color:var(--mut)}
.chip.on{color:var(--ok);border-color:var(--ok)}.chip.off{color:var(--bad);border-color:var(--bad)}
.big{font-size:44px;font-weight:700;min-height:56px;line-height:1.1;word-break:break-word}
.sub{color:var(--mut);font-size:13px}.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin:6px 0}
button{background:#232c37;color:var(--fg);border:1px solid var(--line);border-radius:8px;padding:8px 12px;font:inherit;cursor:pointer}
button.p{background:var(--ac);color:#04202e;border-color:var(--ac);font-weight:600}button.d{color:var(--bad)}button:disabled{opacity:.45}
input,select{background:#0f1318;color:var(--fg);border:1px solid var(--line);border-radius:8px;padding:8px;font:inherit;min-width:0}
input[type=range]{padding:0}label{display:grid;gap:3px;font-size:12px;color:var(--mut)}
.grid2{display:grid;grid-template-columns:1fr 1fr;gap:12px}@media(max-width:620px){.grid2{grid-template-columns:1fr}}
.bars{display:grid;gap:4px}.bar{height:10px;background:#0f1318;border-radius:5px;overflow:hidden}.bar i{display:block;height:100%;background:var(--ac);width:0}
.prog{height:12px;background:#0f1318;border-radius:6px;overflow:hidden}.prog i{display:block;height:100%;background:var(--ok);width:0}
table{width:100%;border-collapse:collapse}td,th{padding:5px 4px;border-bottom:1px solid var(--line);text-align:left;font-size:14px}
#toast{position:fixed;bottom:14px;left:50%;transform:translateX(-50%);background:#000c;padding:8px 14px;border-radius:8px;display:none}
</style></head><body>
<header><h1>SignGloves</h1><span class="chip" id="cL">left</span><span class="chip" id="cR">right</span>
<span class="chip" id="cW">wifi</span><span class="chip" id="cS">sd</span><span class="chip" id="cT">voice</span></header>
<main>
<section><h2>Live recognition</h2>
 <div class="big" id="sign">&nbsp;</div>
 <div class="sub" id="now">&nbsp;</div>
 <div class="sub" id="sent"></div>
 <div class="row"><button onclick="post('/api/sentence/speak')">Speak sentence</button><button onclick="post('/api/sentence/clear')">Clear</button></div>
 <div class="grid2" style="margin-top:8px"><div><div class="sub">Left hand <span id="gL"></span></div><div class="bars" id="bL"></div></div>
 <div><div class="sub">Right hand <span id="gR"></span></div><div class="bars" id="bR"></div></div></div>
</section>
<section><h2>1 · Calibrate</h2>
 <div class="sub">Flex sensors differ per glove and per person. Press, then bend every finger fully and straighten them for 6 s.</div>
 <div class="row"><button class="p" onclick="post('/api/calib/start?secs=6')">Calibrate flex sensors</button>
 <button onclick="post('/api/gyro/zero')">Zero gyros (hold still)</button>
 <button onclick="post('/api/identify?hand=0')">Blink L</button><button onclick="post('/api/identify?hand=1')">Blink R</button></div>
 <div class="sub" id="calst"></div>
</section>
<section><h2>2 · Record signs</h2>
 <div class="sub">Type the word to be spoken (e.g. <b>Hello</b>). Press Record, get ready during the 3 s countdown, then perform the sign (repeat dynamic signs) for the recording time. Record 3+ takes per sign.
 Record a label named <b>_rest</b> with your hands relaxed: names starting with “_” are never spoken, and it lets you repeat a word.</div>
 <div class="row"><input id="lab" list="labs" placeholder="label e.g. Hello" maxlength="24"><datalist id="labs"></datalist>
 <label>seconds<input id="secs" type="number" value="3.5" min="2" max="6" step="0.5" style="width:70px"></label>
 <button class="p" id="recbtn" onclick="rec()">Record</button><button onclick="post('/api/record/stop')">Stop</button></div>
 <div class="sub" id="recst"></div>
 <table id="tbl"></table>
 <div class="row"><a href="/api/dataset.csv"><button>Download dataset.csv</button></a><button class="d" onclick="if(confirm('Delete ALL samples?'))post('/api/dataset/clear')">Delete all samples</button></div>
</section>
<section><h2>3 · Train</h2>
 <div class="sub">Train on the hub (about a minute; uses a balanced subset of up to <span id="tmax"></span> samples) or on a PC with <code>tools/signgloves.py sync</code> (uses everything, usually more accurate).</div>
 <div class="row"><label>hidden units<input id="hid" type="number" value="24" min="8" max="48" style="width:80px"></label>
 <label>epochs<input id="ep" type="number" value="120" min="20" max="300" style="width:80px"></label>
 <button class="p" onclick="post('/api/train?hidden='+hid.value+'&epochs='+ep.value)">Train on hub</button><button onclick="post('/api/train/cancel')">Cancel</button></div>
 <div class="prog"><i id="tp"></i></div><div class="sub" id="tst"></div>
 <div class="row"><a href="/api/model.bin"><button>Download model.bin</button></a>
 <label>upload model<input type="file" id="mf" accept=".bin" onchange="upl()"></label>
 <button class="d" onclick="post('/api/model/clear')">Remove model</button></div>
</section>
<section><h2>Voice (Hack Club AI)</h2>
 <div class="row"><input id="say" placeholder="text to speak" style="flex:1"><button class="p" onclick="post('/api/speak?text='+encodeURIComponent(say.value))">Speak</button>
 <button onclick="post('/api/precache')">Pre-cache label voices</button></div>
 <div class="sub" id="tts"></div>
</section>
<section><h2>Settings</h2>
 <div class="grid2">
 <label>Wi-Fi SSID (for internet / TTS)<input id="ssid"></label><label>Wi-Fi password (blank = keep)<input id="pass" type="password"></label>
 <label>Hack Club AI key <span id="keyst"></span><input id="key" type="password" placeholder="sk-hc-v1-… (blank = keep)"></label>
 <label>Voice id<input id="voice"></label>
 <label>Speak mode<select id="mode"><option value="0">each sign immediately</option><option value="1">whole phrase after a pause</option></select></label>
 <label>Phrase pause (ms)<input id="phr" type="number" min="800" max="10000"></label>
 <label>Min confidence <span id="cv"></span><input id="conf" type="range" min="0.4" max="0.98" step="0.01"></label>
 <label>Volume <span id="vv"></span><input id="vol" type="range" min="0" max="100"></label>
 <label>Speech speed<input id="spd" type="number" step="0.1" min="0.5" max="2"></label>
 <label><span>Voice on</span><select id="tton"><option value="1">yes</option><option value="0">no (beeps only)</option></select></label>
 </div>
 <div class="row"><button class="p" onclick="saveCfg()">Save settings</button><button onclick="if(confirm('Reboot hub?'))post('/api/reboot')">Reboot</button></div>
 <div class="sub" id="net"></div>
</section>
</main><div id="toast"></div>
<script>
const $=id=>document.getElementById(id);let S=null,cfgLoaded=false,busy=false;
function toast(t){const e=$('toast');e.textContent=t;e.style.display='block';clearTimeout(toast.t);toast.t=setTimeout(()=>e.style.display='none',2600)}
async function post(u,body){try{const r=await fetch(u,{method:'POST',body});const t=await r.text();toast(t);return r.ok}catch(e){toast('request failed');return false}}
function rec(){post('/api/record?label='+encodeURIComponent($('lab').value)+'&secs='+$('secs').value)}
async function upl(){const f=$('mf').files[0];if(!f)return;const fd=new FormData();fd.append('model',f,'model.bin');
 try{const r=await fetch('/api/model',{method:'POST',body:fd});toast(await r.text())}catch(e){toast('upload failed')}$('mf').value=''}
function chip(id,on,txt){const e=$(id);e.className='chip '+(on?'on':'off');e.textContent=txt}
function bars(id,g){const e=$(id);if(!e.children.length)for(let i=0;i<5;i++)e.innerHTML+='<div class="bar"><i></i></div>';
 for(let i=0;i<5;i++)e.children[i].firstChild.style.width=Math.round(100*(g.flex[i]||0))+'%'}
function saveCfg(){post('/api/config',JSON.stringify({ssid:$('ssid').value,pass:$('pass').value,key:$('key').value,voice:$('voice').value,
 speakMode:+$('mode').value,phraseMs:+$('phr').value,minConf:+$('conf').value,volume:+$('vol').value,speed:+$('spd').value,ttsOn:$('tton').value=='1'}));$('pass').value='';$('key').value=''}
function render(s){S=s;const g=s.gloves;
 chip('cL',g[0].alive,'L '+(g[0].alive?g[0].hz.toFixed(0)+'Hz':'off'));chip('cR',g[1].alive,'R '+(g[1].alive?g[1].hz.toFixed(0)+'Hz':'off'));
 chip('cW',s.net.sta,s.net.sta?'wifi '+s.net.ip:'AP only');chip('cS',s.sd,s.sd?'SD':'no SD');
 chip('cT',s.cfg.keySet&&s.cfg.ttsOn,s.tts.status=='idle'?'voice':s.tts.status);
 const p=s.pred;$('sign').textContent=(p.lastAgo&&p.lastAgo<3500)?p.last:' ';
 $('now').textContent=p.model?('now: '+(p.label||'…')+' '+Math.round(p.conf*100)+'%'+(p.top.length>1?'   ('+p.top.map(t=>t.l+' '+Math.round(t.p*100)).join(' · ')+')':'')):'no model yet — record and train';
 $('sent').textContent=s.sentence?('sentence: '+s.sentence):(s.spoken?'last spoken: '+s.spoken:'');
 bars('bL',g[0]);bars('bR',g[1]);$('gL').textContent=g[0].alive?'lost '+g[0].lost:'';$('gR').textContent=g[1].alive?'lost '+g[1].lost:'';
 const r=s.rec;$('recst').textContent=r.state==1?'Get ready… '+r.left.toFixed(1)+'s ('+r.label+')':r.state==2?'RECORDING '+r.label+' … '+r.left.toFixed(1)+'s':(r.got?'Last take stored '+r.got+' samples':'');
 $('calst').textContent=s.calib.active?'Calibrating… '+s.calib.left.toFixed(0)+'s — bend all fingers fully':(s.calib.valid?'calibration stored':'not calibrated yet (using full ADC range)');
 const t=s.train;$('tp').style.width=(t.epochs?100*t.epoch/t.epochs:0)+'%';
 $('tst').textContent=t.state==1?`training ${t.epoch}/${t.epochs} loss ${t.loss.toFixed(3)} (${t.samples} samples, ${t.classes} signs)`:t.state==2?`${t.msg}. train acc ${(t.acc*100).toFixed(0)}%`+(t.val>=0?`, hold-out acc ${(t.val*100).toFixed(0)}%`:''):t.state==3?'error: '+t.msg:'';
 $('tmax').textContent=s.data.trainMax;
 const tb=$('tbl');let h='<tr><th>label</th><th>samples</th><th>voice cached</th><th></th></tr>';
 s.data.labels.forEach(l=>{h+=`<tr><td></td><td>${l.c}</td><td>${l.tts?'✓':'–'}</td><td><button class="d" data-l="">delete</button></td></tr>`});
 if(tb.dataset.sig!=JSON.stringify(s.data)){tb.dataset.sig=JSON.stringify(s.data);tb.innerHTML=h;
  [...tb.querySelectorAll('tr')].slice(1).forEach((tr,i)=>{const n=s.data.labels[i].n;tr.children[0].textContent=n;tr.children[0].style.cursor='pointer';
   tr.children[0].onclick=()=>{$('lab').value=n};tr.querySelector('button').onclick=()=>{if(confirm('Delete "'+n+'"?'))post('/api/label/delete?label='+encodeURIComponent(n))}});
  $('labs').innerHTML='';s.data.labels.forEach(l=>{const o=document.createElement('option');o.value=l.n;$('labs').appendChild(o)})}
 $('tts').textContent=s.tts.err?'last TTS error: '+s.tts.err:(s.cfg.keySet?'':'Add your Hack Club AI key below to enable speech. Without it you only hear beeps.');
 $('net').textContent=`AP ${s.net.apIp} · channel ${s.net.ch} · free heap ${(s.heap/1024).toFixed(0)} KB · flash free ${(s.flashFree/1024).toFixed(0)} KB · up ${s.uptime}s`;
 if(!cfgLoaded){cfgLoaded=true;const c=s.cfg;$('ssid').value=c.ssid;$('voice').value=c.voice;$('mode').value=c.speakMode;$('phr').value=c.phraseMs;
  $('conf').value=c.minConf;$('vol').value=c.volume;$('spd').value=c.speed;$('tton').value=c.ttsOn?'1':'0';}
 $('keyst').textContent=s.cfg.keySet?'(set)':'(not set)';$('cv').textContent=(+$('conf').value).toFixed(2);$('vv').textContent=$('vol').value}
async function poll(){if(!busy){busy=true;try{render(await (await fetch('/api/state')).json())}catch(e){}busy=false}setTimeout(poll,450)}
poll();
</script></body></html>)HTML";
