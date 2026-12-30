// The board's own set-up page, served on its own Wi-Fi network (railgun-XXXX) to whoever joins
// it: pick the house's Wi-Fi, type its password, paste the link from slayarr. It asks the board
// three things: /scan (the networks it sees), /state (what it's set to and how joining is going)
// and POST /save. It never shows a saved password or key. Plain text and a black page, as slayarr.
// test/setup_page.py serves this same page on a Mac with a pretend board behind it.
#pragma once
#include <Arduino.h>

static const char SETUP_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Railgun set-up</title>
<style>
:root{--fg:#e6e6e6;--dim:#7d8590;--faint:#2a2f36;--accent:#7df3c1;--bad:#ff6b62}
*{box-sizing:border-box}
html{background:#000}
body{margin:0 auto;max-width:520px;padding:20px 16px 48px;background:#000;color:var(--fg);font:15px/1.5 ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}
h1{margin:0;font-size:15px;font-weight:600;letter-spacing:.12em;color:var(--accent)}
h2{margin:28px 0 8px;font-size:11px;font-weight:400;letter-spacing:.1em;color:var(--dim)}
.dim{color:var(--dim);font-size:12px;margin-top:6px}
button,input{font:inherit;color:inherit}
.net{display:flex;justify-content:space-between;gap:12px;width:100%;text-align:left;background:none;border:0;border-bottom:1px solid var(--faint);padding:12px 2px}
.net.on{color:var(--accent)}
.net span:last-child{color:var(--dim);font-size:12px;white-space:nowrap}
.net span:first-child{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
input{display:block;width:100%;margin-top:10px;padding:12px;font-size:16px;background:#0d0f12;border:1px solid var(--faint);border-radius:6px}
input:focus{outline:none;border-color:var(--accent)}
#go{display:block;width:100%;margin-top:28px;padding:14px;background:none;border:1px solid var(--accent);border-radius:6px;color:var(--accent);letter-spacing:.08em}
#go:disabled{opacity:.45}
#say{margin-top:18px;font-size:13px}
#say div{margin-top:6px}
.ok{color:var(--accent)}.bad{color:var(--bad)}
</style></head><body>
<h1>RAILGUN SET-UP</h1>
<div class="dim" id="who">&nbsp;</div>

<h2>1 · WI-FI</h2>
<div class="dim" id="keepw" hidden></div>
<div id="nets"><div class="dim">looking for networks…</div></div>
<input id="ssid" placeholder="or type its name" autocapitalize="off" autocorrect="off" autocomplete="off" spellcheck="false">
<input id="pass" placeholder="its password" autocapitalize="off" autocorrect="off" autocomplete="off" spellcheck="false">
<div class="dim">2.4 GHz networks only. One that is only 5 GHz won't be in the list.</div>

<h2>2 · YOUR SLAYARR LINK</h2>
<div class="dim" id="keepl">In slayarr: Settings › Railguns › Add a railgun, then Copy the link. Paste it here.</div>
<input id="link" placeholder="https://…#railgun=…" autocapitalize="off" autocorrect="off" autocomplete="off" spellcheck="false">

<button id="go">CONNECT</button>
<div id="say"></div>

<script>
const $ = (id) => document.getElementById(id);
let st = null, sent = false, since = 0;
const ask = async (url, how) => (await fetch(url, how)).json();
const line = (cls, text) => { const d = document.createElement('div'); d.className = cls; d.textContent = text; return d; };

// The networks the board sees, strongest first. Tapping one fills its name in.
function nets(list) {
    const box = $('nets');
    box.replaceChildren();
    if (!list.length) box.append(line('dim', 'no networks seen: type the name below'));
    for (const n of list) {
        const b = document.createElement('button'), a = document.createElement('span'), z = document.createElement('span');
        b.className = 'net' + (n.ssid === $('ssid').value ? ' on' : '');
        a.textContent = n.ssid;
        z.textContent = (n.open ? 'open · ' : '') + (n.rssi > -60 ? 'strong' : n.rssi > -75 ? 'ok' : 'weak');
        b.append(a, z);
        b.onclick = () => { $('ssid').value = n.ssid; nets(list); if (!n.open) $('pass').focus(); };
        box.append(b);
    }
}
async function scan() {
    try {
        const r = await ask('/scan');
        if (r.scanning) return setTimeout(scan, 1500);
        nets(r.nets || []);
    } catch { setTimeout(scan, 2500); }
}

// What the board is set to, and how joining is going once Connect was pressed.
function show() {
    if (!st) return;
    $('who').textContent = `${st.ap} · version ${st.v}`;
    $('keepw').hidden = !st.has.wifi;
    $('keepw').textContent = st.has.wifi ? `Knows ${st.known} network${st.known === 1 ? '' : 's'}. Adding one here keeps the others, even one that isn't in range.` : '';
    if (st.has.link) $('keepl').textContent = `Linked to ${st.host}${st.name ? ` as "${st.name}"` : ''}. Leave this empty to keep it, or paste a new link.`;
    if (!sent) return;
    const say = $('say'), waited = (Date.now() - since) / 1000;
    say.replaceChildren();
    if (st.wifi === 'ok') say.append(line('ok', `wi-fi: joined ${st.ssid} ✓`));
    else if (st.wifi === 'failed') say.append(line('bad', `wi-fi: couldn't join ${st.ssid}. If it's in another house, it's saved. If it's here, check the password, and that it's a 2.4 GHz network.`),
        ...(st.on && st.on !== st.ssid ? [line('dim', `It's still on ${st.on}, as before.`)] : []));
    else say.append(line('dim', `wi-fi: joining ${st.ssid}…`));
    if (st.wifi === 'ok') {
        if (st.server === 'linked') say.append(line('ok', `slayarr: connected to ${st.host}${st.name ? ` as "${st.name}"` : ''} ✓`),
            line('', "Done. It's in slayarr's list of railguns now, with the TVs it finds. This network closes in a minute."));
        else if (st.server === 'none') say.append(line('bad', 'slayarr: no link yet. Paste one above.'));
        else say.append(line(waited > 25 ? 'bad' : 'dim', `slayarr: ${st.server}`));
    }
    $('go').disabled = st.wifi === 'joining' || (st.wifi === 'ok' && st.server === 'linked');
}
async function poll() {
    try { st = await ask('/state'); show(); } catch { }
    setTimeout(poll, 2000);
}

$('go').onclick = async () => {
    const say = $('say');
    $('go').disabled = true;
    say.replaceChildren(line('dim', 'saving…'));
    try {
        const r = await ask('/save', { method: 'POST', body: new URLSearchParams({ ssid: $('ssid').value.trim(), pass: $('pass').value, link: $('link').value.trim() }) });
        if (r.error) { say.replaceChildren(line('bad', r.error)); $('go').disabled = false; return; }
        sent = true;
        since = Date.now();
        say.replaceChildren(line('dim', 'Saved. Joining… if this page stops answering for a moment, stay on this network.'));
    } catch {
        say.replaceChildren(line('bad', "Couldn't reach the railgun. Are you still on its Wi-Fi network?"));
        $('go').disabled = false;
    }
};
scan();
poll();
</script></body></html>
)HTML";
