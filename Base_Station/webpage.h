/*
 * ============================================================================
 *  webpage.h - Embedded web dashboard for the livestock monitoring base station
 * ============================================================================
 *
 *  The entire user interface (HTML + CSS + JavaScript) is stored in flash via
 *  PROGMEM and served straight from the ESP32 with server.send_P(). There are
 *  no external stylesheets, fonts, scripts or CDN dependencies, so the whole
 *  dashboard works on an isolated Access Point with no Internet connection.
 *
 *  The page polls /data once per second with the Fetch API and patches the DOM
 *  in place - it never reloads.
 * ============================================================================
 */

#ifndef WEBPAGE_H
#define WEBPAGE_H

#include <Arduino.h>

const char INDEX_HTML[] PROGMEM = R"HTMLPAGE(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Smart Livestock Monitoring System</title>
<style>
  :root{
    --bg:#0b1015;
    --panel:#141c24;
    --panel-2:#1b252f;
    --line:#243240;
    --text:#e8eef5;
    --muted:#8ba0b4;
    --accent:#22d3a6;
    --accent-dim:#0f7a61;
    --warn:#ffb020;
    --danger:#ff4d5e;
    --shadow:0 6px 24px rgba(0,0,0,.45);
  }
  *{box-sizing:border-box;margin:0;padding:0}
  body{
    background:var(--bg);
    background-image:radial-gradient(900px 500px at 15% -10%, #16303a 0%, transparent 60%),
                     radial-gradient(700px 400px at 90% 0%, #1a2340 0%, transparent 55%);
    color:var(--text);
    font-family:system-ui,-apple-system,"Segoe UI",Roboto,Helvetica,Arial,sans-serif;
    min-height:100vh;
    padding:16px;
    -webkit-font-smoothing:antialiased;
  }
  .wrap{max-width:1180px;margin:0 auto}

  header{
    display:flex;align-items:center;justify-content:space-between;
    gap:16px;flex-wrap:wrap;
    background:linear-gradient(180deg,var(--panel) 0%,rgba(20,28,36,.75) 100%);
    border:1px solid var(--line);border-radius:16px;
    padding:18px 22px;margin-bottom:16px;box-shadow:var(--shadow);
  }
  .brand{display:flex;align-items:center;gap:14px}
  .brand .logo{
    width:44px;height:44px;border-radius:12px;flex:none;
    background:linear-gradient(135deg,var(--accent),#2b7cff);
    display:grid;place-items:center;font-size:22px;
    box-shadow:0 0 18px rgba(34,211,166,.35);
  }
  h1{font-size:19px;font-weight:650;letter-spacing:.2px}
  .sub{color:var(--muted);font-size:12.5px;margin-top:3px}

  .status-pill{
    display:inline-flex;align-items:center;gap:9px;
    padding:9px 16px;border-radius:999px;font-weight:650;font-size:13.5px;
    border:1px solid var(--line);background:var(--panel-2);white-space:nowrap;
  }
  .status-pill .dot{width:10px;height:10px;border-radius:50%;background:var(--muted)}
  .status-pill.online{color:var(--accent);border-color:var(--accent-dim);background:rgba(34,211,166,.10)}
  .status-pill.online .dot{background:var(--accent);animation:pulse 1.6s ease-in-out infinite}
  .status-pill.offline{color:var(--danger);border-color:#5c1f27;background:rgba(255,77,94,.10)}
  .status-pill.offline .dot{background:var(--danger)}
  @keyframes pulse{
    0%,100%{box-shadow:0 0 0 0 rgba(34,211,166,.55)}
    50%{box-shadow:0 0 0 7px rgba(34,211,166,0)}
  }

  #alerts{display:grid;gap:9px;margin-bottom:16px}
  .alert{
    border:1px solid #5c1f27;background:rgba(255,77,94,.12);color:#ffd7db;
    padding:12px 15px;border-radius:11px;font-size:13.5px;font-weight:550;
    display:flex;align-items:center;gap:10px;
    animation:slideIn .3s ease both;
  }
  .alert .ico{color:var(--danger);font-size:15px}
  @keyframes slideIn{from{opacity:0;transform:translateY(-6px)}to{opacity:1;transform:none}}

  .grid{
    display:grid;gap:13px;margin-bottom:16px;
    grid-template-columns:repeat(auto-fit,minmax(215px,1fr));
  }
  .card{
    background:linear-gradient(180deg,var(--panel) 0%,var(--panel-2) 100%);
    border:1px solid var(--line);border-radius:14px;padding:16px 17px;
    box-shadow:var(--shadow);
    transition:transform .18s ease,border-color .18s ease,box-shadow .18s ease;
  }
  .card:hover{transform:translateY(-3px);border-color:#31465a;box-shadow:0 10px 28px rgba(0,0,0,.5)}
  .card .label{
    color:var(--muted);font-size:11px;font-weight:650;
    text-transform:uppercase;letter-spacing:.9px;margin-bottom:9px;
  }
  .card .value{font-size:27px;font-weight:680;line-height:1.15;word-break:break-word}
  .card .value.sm{font-size:19px}
  .card .unit{font-size:14px;color:var(--muted);font-weight:550;margin-left:3px}
  .card .foot{color:var(--muted);font-size:11.5px;margin-top:7px}
  .value.ok{color:var(--accent)}
  .value.warn{color:var(--warn)}
  .value.bad{color:var(--danger)}
  .flash{animation:flash .55s ease}
  @keyframes flash{0%{background:rgba(34,211,166,.16)}100%{background:transparent}}

  .bars{display:flex;align-items:flex-end;gap:4px;height:30px;margin-top:5px}
  .bars i{
    width:9px;border-radius:2px;background:#2a3947;
    transition:background .25s ease,height .25s ease;
  }
  .bars i:nth-child(1){height:26%}
  .bars i:nth-child(2){height:44%}
  .bars i:nth-child(3){height:62%}
  .bars i:nth-child(4){height:81%}
  .bars i:nth-child(5){height:100%}
  .bars i.on{background:var(--accent)}
  .bars i.on.mid{background:var(--warn)}
  .bars i.on.low{background:var(--danger)}

  .panel{
    background:linear-gradient(180deg,var(--panel) 0%,var(--panel-2) 100%);
    border:1px solid var(--line);border-radius:14px;
    padding:16px 17px;margin-bottom:16px;box-shadow:var(--shadow);
  }
  .panel h2{
    font-size:12.5px;text-transform:uppercase;letter-spacing:1px;
    color:var(--muted);margin-bottom:13px;font-weight:650;
  }
  .loc{display:flex;align-items:center;justify-content:space-between;gap:14px;flex-wrap:wrap}
  .coords{font-size:16.5px;font-weight:620;font-variant-numeric:tabular-nums}
  .coords small{display:block;color:var(--muted);font-size:11.5px;font-weight:500;margin-top:5px}
  .btn{
    display:inline-flex;align-items:center;gap:9px;text-decoration:none;
    background:linear-gradient(135deg,var(--accent),#12a37f);color:#04201a;
    font-weight:700;font-size:13.5px;padding:11px 19px;border-radius:11px;
    border:none;cursor:pointer;transition:transform .15s ease,filter .15s ease,opacity .15s ease;
    white-space:nowrap;
  }
  .btn:hover{transform:translateY(-2px);filter:brightness(1.08)}
  .btn:active{transform:translateY(0)}
  .btn.disabled{opacity:.4;pointer-events:none;filter:grayscale(1)}

  .tablewrap{overflow-x:auto;-webkit-overflow-scrolling:touch}
  table{width:100%;border-collapse:collapse;font-size:13px;min-width:520px}
  thead th{
    text-align:left;color:var(--muted);font-size:10.5px;font-weight:650;
    text-transform:uppercase;letter-spacing:.8px;
    padding:9px 11px;border-bottom:1px solid var(--line);white-space:nowrap;
  }
  tbody td{padding:10px 11px;border-bottom:1px solid rgba(36,50,64,.55);font-variant-numeric:tabular-nums}
  tbody tr{animation:fadeRow .35s ease both}
  tbody tr:hover{background:rgba(255,255,255,.025)}
  @keyframes fadeRow{from{opacity:0}to{opacity:1}}
  .tag{
    display:inline-block;padding:3px 10px;border-radius:999px;
    font-size:10.5px;font-weight:700;letter-spacing:.4px;
  }
  .tag.ok{background:rgba(34,211,166,.15);color:var(--accent)}
  .tag.bad{background:rgba(255,77,94,.15);color:var(--danger)}
  .tag.warn{background:rgba(255,176,32,.15);color:var(--warn)}
  .empty{color:var(--muted);font-size:13px;padding:20px 4px;text-align:center}

  footer{color:var(--muted);font-size:11.5px;text-align:center;padding:8px 0 22px;line-height:1.7}

  @media (max-width:640px){
    body{padding:11px}
    h1{font-size:16.5px}
    .card .value{font-size:23px}
    header{padding:15px 17px}
  }
</style>
</head>
<body>
<div class="wrap">

  <header>
    <div class="brand">
      <div class="logo">&#128046;</div>
      <div>
        <h1>Smart Livestock Monitoring System</h1>
        <div class="sub">LoRa 433 MHz &middot; ESP32 Base Station &middot; <span id="animalId">--</span></div>
      </div>
    </div>
    <div id="statusPill" class="status-pill"><span class="dot"></span><span id="statusText">CONNECTING</span></div>
  </header>

  <div id="alerts"></div>

  <div class="grid">
    <div class="card">
      <div class="label">Body Temperature</div>
      <div class="value" id="temp">--<span class="unit">&deg;C</span></div>
      <div class="foot" id="tempFoot">Waiting for data</div>
    </div>
    <div class="card">
      <div class="label">Distance From Base</div>
      <div class="value" id="distance">--<span class="unit">m</span></div>
      <div class="foot" id="distanceFoot">Requires a GPS fix</div>
    </div>
    <div class="card">
      <div class="label">Signal Strength</div>
      <div class="value sm" id="rssi">-- <span class="unit">dBm</span></div>
      <div class="bars" id="bars"><i></i><i></i><i></i><i></i><i></i></div>
      <div class="foot" id="quality">No link</div>
    </div>
    <div class="card">
      <div class="label">Signal To Noise</div>
      <div class="value" id="snr">--<span class="unit">dB</span></div>
      <div class="foot">LoRa SNR of last packet</div>
    </div>
    <div class="card">
      <div class="label">Battery</div>
      <div class="value" id="battery">--<span class="unit">V</span></div>
      <div class="foot" id="batteryFoot">Collar power</div>
    </div>
    <div class="card">
      <div class="label">GPS Status</div>
      <div class="value sm" id="gps">--</div>
      <div class="foot" id="gpsFoot">Satellites: --</div>
    </div>
    <div class="card">
      <div class="label">Packets Received</div>
      <div class="value" id="received">--</div>
      <div class="foot" id="lossFoot">Lost: -- (--%)</div>
    </div>
    <div class="card">
      <div class="label">Packet Counter</div>
      <div class="value" id="counter">--</div>
      <div class="foot" id="lastUpdate">Last update: --</div>
    </div>
  </div>

  <div class="panel">
    <h2>Current Location</h2>
    <div class="loc">
      <div class="coords">
        <span id="lat">--</span>, <span id="lon">--</span>
        <small id="baseCoords">Base station: --</small>
      </div>
      <a id="mapBtn" class="btn disabled" href="#" target="_blank" rel="noopener">&#128205; Open in Google Maps</a>
    </div>
  </div>

  <div class="panel">
    <h2>Packet History</h2>
    <div class="tablewrap">
      <table>
        <thead>
          <tr>
            <th>Time</th><th>Packet</th><th>Temp (&deg;C)</th>
            <th>RSSI (dBm)</th><th>SNR (dB)</th><th>Status</th>
          </tr>
        </thead>
        <tbody id="historyBody">
          <tr><td colspan="6" class="empty">No packets received yet.</td></tr>
        </tbody>
      </table>
    </div>
  </div>

  <footer>
    IoT-Based Livestock Tracking and Health Monitoring System<br>
    ESP32 &middot; SX1278 LoRa &middot; NEO-6M GPS &middot; DS18B20 &middot; Base uptime <span id="uptime">--</span>
  </footer>

</div>

<script>
"use strict";

/* Poll interval for the AJAX refresh, in milliseconds. */
var POLL_MS = 1000;

/* Remembers the last packet counter so new data can be flashed in the UI. */
var lastSeenCounter = -1;
/* Consecutive failed fetches - used to mark the dashboard itself as offline. */
var fetchFailures = 0;

function el(id){ return document.getElementById(id); }

/* Format a millisecond uptime as HH:MM:SS. */
function formatUptime(ms){
  var total = Math.floor(ms/1000);
  var h = Math.floor(total/3600);
  var m = Math.floor((total%3600)/60);
  var s = total%60;
  return (h<10?"0":"")+h+":"+(m<10?"0":"")+m+":"+(s<10?"0":"")+s;
}

/* Render "x seconds ago" for the age of the most recent packet. */
function formatAge(ms){
  if(ms < 0) return "--";
  var s = Math.floor(ms/1000);
  if(s < 1)  return "just now";
  if(s < 60) return s + " s ago";
  var m = Math.floor(s/60);
  if(m < 60) return m + " min ago";
  return Math.floor(m/60) + " h ago";
}

/* Wall-clock label from the browser, offset backwards by the packet age. */
function clockFromAge(ageMs){
  var t = new Date(Date.now() - ageMs);
  return t.toLocaleTimeString();
}

/* Briefly highlight a card when a fresh packet updates it. */
function flash(node){
  node.classList.remove("flash");
  void node.offsetWidth;      /* force reflow so the animation restarts */
  node.classList.add("flash");
}

/* Paint the five-segment signal meter from a 0-5 strength value. */
function renderBars(strength){
  var bars = el("bars").children;
  for(var i=0;i<bars.length;i++){
    bars[i].className = "";
    if(i < strength){
      var cls = "on";
      if(strength <= 1) cls += " low";
      else if(strength <= 3) cls += " mid";
      bars[i].className = cls;
    }
  }
}

/* Rebuild the alert stack. Empty list removes the whole block. */
function renderAlerts(list){
  var box = el("alerts");
  box.innerHTML = "";
  if(!list || !list.length) return;
  for(var i=0;i<list.length;i++){
    var d = document.createElement("div");
    d.className = "alert";
    d.innerHTML = '<span class="ico">&#9888;</span><span></span>';
    d.lastChild.textContent = list[i];
    box.appendChild(d);
  }
}

/* Redraw the packet history table, newest row first. */
function renderHistory(rows){
  var body = el("historyBody");
  if(!rows || !rows.length){
    body.innerHTML = '<tr><td colspan="6" class="empty">No packets received yet.</td></tr>';
    return;
  }
  var html = "";
  for(var i=0;i<rows.length;i++){
    var r = rows[i];
    var tagClass = r.ok ? "ok" : "bad";
    var tagText  = r.ok ? "OK" : "FAULT";
    html += "<tr>"
         +  "<td>" + clockFromAge(r.age) + "</td>"
         +  "<td>#" + r.counter + "</td>"
         +  "<td>" + (r.tempOk ? r.temp.toFixed(2) : "&mdash;") + "</td>"
         +  "<td>" + r.rssi + "</td>"
         +  "<td>" + r.snr.toFixed(2) + "</td>"
         +  '<td><span class="tag ' + tagClass + '">' + tagText + "</span></td>"
         +  "</tr>";
  }
  body.innerHTML = html;
}

/* Apply one /data response to the whole dashboard. */
function render(d){
  var fresh = (d.counter !== lastSeenCounter);
  lastSeenCounter = d.counter;

  el("animalId").textContent = d.id && d.id.length ? d.id : "no collar seen";

  /* ---- link status ---- */
  var pill = el("statusPill");
  pill.className = "status-pill " + (d.online ? "online" : "offline");
  el("statusText").textContent = d.online ? "ONLINE" : "OFFLINE";

  /* ---- temperature, colour coded against the health thresholds ---- */
  var tempNode = el("temp");
  if(d.hasData && d.tempOk){
    tempNode.innerHTML = d.temp.toFixed(2) + '<span class="unit">&deg;C</span>';
    tempNode.className = "value " + (d.temp > d.tempHigh || d.temp < d.tempLow ? "bad" : "ok");
    el("tempFoot").textContent = "Healthy range " + d.tempLow.toFixed(1) + " - " + d.tempHigh.toFixed(1) + " C";
  }else{
    tempNode.innerHTML = 'FAULT<span class="unit"></span>';
    tempNode.className = "value bad";
    el("tempFoot").textContent = d.hasData ? "DS18B20 disconnected" : "Waiting for data";
  }
  if(fresh) flash(tempNode.parentNode);

  /* ---- distance ---- */
  if(d.hasData && d.gpsOk){
    el("distance").innerHTML = (d.distance >= 1000
        ? (d.distance/1000).toFixed(2) + '<span class="unit">km</span>'
        : d.distance.toFixed(0) + '<span class="unit">m</span>');
    el("distanceFoot").textContent = "Haversine from base station";
  }else{
    el("distance").innerHTML = '--<span class="unit">m</span>';
    el("distanceFoot").textContent = "Requires a GPS fix";
  }

  /* ---- radio ---- */
  el("rssi").innerHTML = (d.hasData ? d.rssi : "--") + ' <span class="unit">dBm</span>';
  el("snr").innerHTML  = (d.hasData ? d.snr.toFixed(2) : "--") + '<span class="unit">dB</span>';
  el("quality").textContent = d.quality;
  renderBars(d.hasData ? d.bars : 0);

  /* ---- battery ---- */
  var batt = el("battery");
  batt.innerHTML = (d.hasData ? d.battery.toFixed(2) : "--") + '<span class="unit">V</span>';
  batt.className = "value" + (d.hasData && d.battery < 3.4 ? " warn" : "");

  /* ---- GPS ---- */
  var gpsNode = el("gps");
  gpsNode.textContent = d.hasData ? (d.gpsOk ? "FIX ACQUIRED" : "NO FIX") : "--";
  gpsNode.className = "value sm " + (d.hasData ? (d.gpsOk ? "ok" : "bad") : "");
  el("gpsFoot").textContent = "Satellites: " + (d.hasData ? d.sats : "--");

  /* ---- counters ---- */
  el("received").textContent = d.received;
  el("lossFoot").textContent = "Lost: " + d.lost + " (" + d.lossPercent.toFixed(1) + "%)";
  el("counter").textContent  = d.hasData ? d.counter : "--";
  el("lastUpdate").textContent = d.hasData
      ? "Last update: " + clockFromAge(d.age) + " (" + formatAge(d.age) + ")"
      : "Last update: --";

  /* ---- location and maps link ---- */
  el("lat").textContent = d.hasData && d.gpsOk ? d.lat.toFixed(6) : "--";
  el("lon").textContent = d.hasData && d.gpsOk ? d.lon.toFixed(6) : "--";
  el("baseCoords").textContent = "Base station: " + d.baseLat.toFixed(6) + ", " + d.baseLon.toFixed(6);

  var btn = el("mapBtn");
  if(d.hasData && d.gpsOk){
    btn.href = "https://maps.google.com/?q=" + d.lat.toFixed(6) + "," + d.lon.toFixed(6);
    btn.className = "btn";
  }else{
    btn.href = "#";
    btn.className = "btn disabled";
  }

  el("uptime").textContent = formatUptime(d.uptime);

  renderAlerts(d.alerts);
  renderHistory(d.history);
}

/* Shown when the browser cannot reach the ESP32 at all. */
function renderDisconnected(){
  var pill = el("statusPill");
  pill.className = "status-pill offline";
  el("statusText").textContent = "NO CONNECTION";
  renderAlerts(["Lost connection to the base station. Check that you are still joined to the CowTracker Wi-Fi network."]);
}

/* One AJAX cycle: fetch, render, and schedule the next poll. */
function poll(){
  fetch("/data", {cache:"no-store"})
    .then(function(r){
      if(!r.ok) throw new Error("HTTP " + r.status);
      return r.json();
    })
    .then(function(d){
      fetchFailures = 0;
      render(d);
    })
    .catch(function(){
      fetchFailures++;
      if(fetchFailures >= 3) renderDisconnected();
    });
}

poll();
setInterval(poll, POLL_MS);
</script>
</body>
</html>
)HTMLPAGE";

#endif  /* WEBPAGE_H */
