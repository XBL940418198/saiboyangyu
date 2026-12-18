#include "network.h"
#include "aquarium.h"
#include "config.h"
#include "sdcard.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <SD_MMC.h>
#include <Update.h>
#include <WiFi.h>

namespace
{
WebServer server(80);
DNSServer dnsServer;
Preferences prefs;
// ---- WiFi 连接状态：网页弹窗要能看到「正在连 / 成功 / 失败原因」 ----
enum class WifiState : uint8_t { Idle = 0, Connecting = 1, Connected = 2, Failed = 3 };

WifiState wifiState = WifiState::Idle;
char wifiMessage[96] = "";
uint32_t wifiAttemptMs = 0;
uint8_t wifiReason = 0;

constexpr uint32_t WifiTimeoutMs = 16000;

bool webReady = false;

// 页面放在 flash 里，不占 RAM。
const char IndexHtml[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>赛博养鱼</title>
<style>
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0 auto;max-width:520px;padding:18px 16px 40px;background:#05080d;color:#dff3ff;
font:15px/1.5 -apple-system,"PingFang SC","Microsoft YaHei",sans-serif}
h1{font-size:19px;margin:0 0 3px;letter-spacing:.5px}
.sub{color:#5f7f95;font-size:12px;margin-bottom:16px}
.card{background:#0c141d;border:1px solid #16303f;border-radius:14px;padding:14px;margin-bottom:13px}
.card h2{font-size:13px;color:#79c7e8;margin:0 0 11px;font-weight:500;letter-spacing:.4px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.stat{background:#0a1a22;border-radius:10px;padding:10px 12px}
.stat b{display:block;font-size:23px;font-weight:500;color:#5fe3c8;font-variant-numeric:tabular-nums}
.stat span{font-size:11px;color:#5f7f95}
button{width:100%;border:0;border-radius:11px;padding:13px;font-size:14px;font-weight:500;
background:#14232e;color:#bfe6f5;margin-top:9px;transition:opacity .12s}
button:active{opacity:.7}
.pri{background:#12b39a;color:#02181a}
.warn{background:#3a1b12;color:#ffb499}
input{width:100%;background:#08131a;border:1px solid #16303f;border-radius:10px;color:#dff3ff;
padding:11px 12px;font-size:14px;margin-top:8px}
.row{display:flex;gap:9px}.row>*{flex:1}
.dot{display:inline-block;width:7px;height:7px;border-radius:50%;background:#3d5a6a;
margin-right:6px;vertical-align:1px}
.on{background:#2ee6a8;box-shadow:0 0 8px #2ee6a8}
.modal{position:fixed;inset:0;background:rgba(0,0,0,.78);display:none;align-items:center;justify-content:center;padding:22px;z-index:99}
.modal.show{display:flex}
.mbox{width:100%;max-width:330px;background:#0c141d;border:1px solid #1e3a5f;border-radius:16px;padding:18px 16px}
.mbox h3{margin:0 0 8px;font-size:16px;color:#e6f7ff}
.mbox p{margin:0 0 14px;font-size:13px;line-height:1.65;color:#88abc0;white-space:pre-line}
.foot{text-align:center;color:#33505f;font-size:11px;margin-top:16px}
.sizes{margin-top:11px;display:flex;flex-wrap:wrap;gap:6px}
.sizes i{font-style:normal;background:#0a1a22;border-radius:7px;padding:4px 9px;font-size:12px;color:#5fe3c8}
.scn{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.scn button{margin:0;padding:11px 6px;font-size:12px}
.scn button.sel{background:#12463c;color:#9dffe4;box-shadow:inset 0 0 0 1px #2ee6a8}
</style></head><body>
<h1>赛博养鱼</h1>
<div class="sub"><span id="dot" class="dot"></span><span id="conn">连接中…</span></div>

<div class="card"><h2>鱼缸状态</h2><div class="grid">
<div class="stat"><b id="fish">-</b><span>在缸里的鱼</span></div>
<div class="stat"><b id="food">-</b><span>鱼食颗粒</span></div>
</div><div class="sizes" id="sizes"></div></div>

<div class="card"><h2>互动</h2>
<div class="row">
<button class="pri" onclick="go('/api/feed')">投喂</button>
<button class="warn" onclick="go('/api/scare')">惊吓</button>
</div>
<div class="row">
<button onclick="go('/api/release')">放一条鱼</button>
<button onclick="go('/api/clear')">清空鱼缸</button>
</div>
<button id="salv" class="warn" onclick="salvage()">打捞死鱼（0）</button></div>

<div class="card"><h2>底部场景</h2><div class="scn" id="scn"></div></div>

<div class="card"><h2>连接家里 WiFi</h2><div id="wifiNow" style="font-size:12px;color:#5f8496;margin:-2px 0 4px">—</div>
<input id="s" placeholder="WiFi 名称">
<input id="p" type="password" placeholder="密码">
<div class="row">
<button class="pri" onclick="saveWifi()">保存并连接</button>
<button onclick="go('/api/wifi?ssid=&amp;pass=')">清除</button>
</div>
<button onclick="reboot()">重启设备</button></div>

<div class="card"><h2>固件升级</h2>
<p style="font-size:12px;color:#5f8496;margin:0 0 10px;line-height:1.5">选择 .bin 文件上传，升级期间不要断电。失败会自动留在旧固件。</p>
<input type="file" id="fw" accept=".bin" style="width:100%;color:#7fa8b8;font-size:12px;margin-bottom:10px">
<button class="pri" onclick="doUpdate()">上传并升级</button>
<div id="otast" style="font-size:12px;color:#5fe3c8;margin-top:8px;height:16px"></div></div>

<div class="foot" id="ver"></div>
<div class="foot"><a href="#" onclick="dbgStarve();return false" style="color:#2a4352;text-decoration:none">测试：让一条鱼饿死</a></div>
<div class="modal" id="wifiModal"><div class="mbox">
<h3 id="wmTitle">连接中</h3><p id="wmBody"></p>
<button onclick="closeWifiModal()">关闭</button></div></div>
<script>
var $=function(i){return document.getElementById(i)};
var updating=false;
var SCENES=['🌿 海草丛','🪸 珊瑚礁','⛵ 沉船','💰 宝箱','🏜️ 沙丘','⬛ 纯黑','🌈 霓虹','🐠 珊瑚礁','🤖 机器人','🧸 布偶熊','🤿 潜水头盔'];
function pickScene(i){ if(!updating) go('/api/scene?v='+i); }
function buildScenes(){
 var h='';
 for(var i=0;i<SCENES.length;i++) h+='<button id="sc'+i+'" onclick="pickScene('+i+')">'+SCENES[i]+'</button>';
 $('scn').innerHTML=h;
}
function go(u){if(updating)return;fetch(u).then(refresh).catch(function(){})}
function refresh(){
 if(updating) return;
 fetch('/api/status').then(function(r){return r.json()}).then(function(j){
  $('fish').textContent=j.fish; $('food').textContent=j.food;
  $('sizes').innerHTML=(j.grow||[]).map(function(v){return '<i>'+v+'%</i>'}).join('');
  var d=j.dead||0;
  $('salv').textContent='打捞死鱼（'+d+'）';
  $('salv').style.opacity = d>0 ? '1' : '.4';
  var sc=j.scene||0;
  for(var i=0;i<SCENES.length;i++){ var b=$('sc'+i); if(b) b.className=(i===sc)?'sel':''; }
  $('dot').className='dot on';
  $('conn').textContent = j.sta ? ('已连 '+j.ssid+' · '+j.ip) : '热点已开 · 192.168.4.1';
  $('wifiNow').textContent = j.sta ? ('已连接 '+j.ssid+' · '+j.ip+' · '+j.rssi+' dBm')
    : (j.wstate===1 ? '正在连接…' : (j.wstate===3 ? ('未连接：'+(j.wmsg||'')) : '未连接（只用热点）'));
  $('ver').textContent='固件 '+j.ver+' · '+j.fps+' fps · 运行 '+j.up+'s';
 }).catch(function(){ $('dot').className='dot'; $('conn').textContent='连接断开'; });
}
function wifiModal(t, b){ $('wmTitle').textContent=t; $('wmBody').textContent=b; $('wifiModal').classList.add('show'); }
function closeWifiModal(){ $('wifiModal').classList.remove('show'); }
var wifiTimer=null;
function saveWifi(){
 var s=$('s').value.trim(), p=$('p').value;
 if(!s){ alert('请填写 WiFi 名称'); return; }
 wifiModal('正在连接 '+s, '请稍候，最多等 16 秒…');
 fetch('/api/wifi?ssid='+encodeURIComponent(s)+'&pass='+encodeURIComponent(p))
  .then(function(r){return r.json()})
  .then(function(){ if(wifiTimer) clearInterval(wifiTimer); var tries=0;
    wifiTimer=setInterval(function(){
      tries++;
      fetch('/api/wifistate').then(function(r){return r.json()}).then(function(j){
        if(j.state===2){ clearInterval(wifiTimer); wifiTimer=null;
          wifiModal('✅ 已连接 '+s, '设备 IP：'+j.ip+'\n信号强度：'+j.rssi+' dBm\n\n以后用这个地址访问控制台');
        } else if(j.state===3){ clearInterval(wifiTimer); wifiTimer=null;
          wifiModal('❌ 连接失败', (j.msg||'原因未知')+'\n\n请检查名称和密码后重试');
        } else if(tries>=24){ clearInterval(wifiTimer); wifiTimer=null;
          wifiModal('⏱ 连接超时', '设备没有回应，可能信号太弱');
        }
      }).catch(function(){ if(tries>=24){ clearInterval(wifiTimer); wifiModal('⏱ 连接超时','设备没有回应'); } });
    }, 800);
  })
  .catch(function(){ wifiModal('请求失败','连不上设备，请确认手机还连着设备热点'); });
}
function reboot(){
 if(!confirm('确定重启设备？鱼群状态会保留。')) return;
 fetch('/api/reboot').catch(function(){});
 $('conn').textContent='正在重启…'; $('dot').className='dot';
}
function salvage(){
 if(!confirm('把缸底的死鱼全部捞走？')) return;
 go('/api/salvage');
}
function dbgStarve(){
 if(!confirm('测试用：让一条鱼在 6 秒内饿死？')) return;
 go('/api/debug/starve');
}
function doUpdate(){
 var f=$('fw').files[0];
 if(!f){ alert('先选一个 .bin 文件'); return; }
 if(!confirm('上传 '+f.name+' 并重启？期间不要断电。')) return;
 updating=true;
 var fd=new FormData(); fd.append('firmware', f, f.name);
 var xhr=new XMLHttpRequest();
 xhr.open('POST','/api/update');
 xhr.upload.onprogress=function(e){
  if(e.lengthComputable) $('otast').textContent='上传中 '+Math.round(e.loaded/e.total*100)+'%';
 };
 xhr.onload=function(){
  updating=false;
  $('otast').textContent = xhr.status==200 ? '升级成功，设备正在重启…' : ('失败：'+xhr.responseText);
 };
 xhr.onerror=function(){ $('otast').textContent='连接中断，设备可能正在重启，稍后刷新页面'; };
 xhr.send(fd);
 $('otast').textContent='准备上传…';
}
buildScenes(); refresh(); setInterval(refresh,2000);
</script></body></html>
)HTML";

void sendJson(const String &body)
{
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", body);
}

void handleRoot()
{
    server.send_P(200, "text/html", IndexHtml);
}

void handleStatus()
{
    const AquariumStats stats = aquariumStats();
    const bool sta = WiFi.status() == WL_CONNECTED;

    String json = "{\"fish\":";
    json += stats.fishVisible;
    json += ",\"dead\":";
    json += stats.deadFish;
    json += ",\"scene\":";
    json += stats.scene;
    json += ",\"sd\":";
    json += sdCardReady() ? 1 : 0;
    json += ",\"sdUsed\":";
    json += sdUsedMb();
    json += ",\"sdTotal\":";
    json += sdTotalMb();
    json += ",\"food\":";
    json += stats.foodPellets;
    json += ",\"bubbles\":";
    json += stats.bubbles;
    json += ",\"feeding\":";
    json += stats.feeding ? 1 : 0;
    json += ",\"fps\":";
    json += stats.fps;
    json += ",\"grow\":[";
    for (uint8_t i = 0; i < stats.grownCount; ++i)
    {
        if (i)
            json += ",";
        json += stats.grown[i];
    }
    json += "]";
    json += ",\"sta\":";
    json += sta ? 1 : 0;
    json += ",\"wstate\":";
    json += static_cast<uint8_t>(wifiState);
    json += ",\"wmsg\":\"";
    json += wifiMessage;
    json += "\",\"rssi\":";
    json += sta ? WiFi.RSSI() : 0;
    json += ",\"ssid\":\"";
    json += sta ? WiFi.SSID() : String();
    json += "\",\"ip\":\"";
    json += sta ? WiFi.localIP().toString() : String();
    json += "\",\"heap\":";
    json += static_cast<unsigned long>(ESP.getFreeHeap());
    json += ",\"up\":";
    json += static_cast<unsigned long>(millis() / 1000);
    json += ",\"ver\":\"";
    json += ProductVersion;
    json += "\"}";
    sendJson(json);
}

void handleFeed()
{
    aquariumFeed();
    sendJson("{\"ok\":1}");
}

void handleScare()
{
    aquariumStartle();
    sendJson("{\"ok\":1}");
}

void handleClear()
{
    aquariumClear();
    sendJson("{\"ok\":1}");
}

void handleRelease()
{
    aquariumRelease();
    sendJson("{\"ok\":1}");
}

void handleSalvage()
{
    aquariumSalvage();
    sendJson("{\"ok\":1}");
}

void handleScene()
{
    const int value = server.arg("v").toInt();
    if (value < 0 || value >= AquariumSceneCount)
    {
        sendJson("{\"ok\":0,\"error\":\"bad scene\"}");
        return;
    }
    aquariumSetScene(static_cast<uint8_t>(value));
    sendJson("{\"ok\":1}");
}

// 调试用：确认 SD 卡挂上了、目录里能看到什么。
void handleSdList()
{
    if (!sdCardReady())
    {
        sendJson("{\"ok\":0,\"error\":\"no card\"}");
        return;
    }

    String json = "{\"ok\":1,\"type\":\"";
    json += sdCardType();
    json += "\",\"usedMb\":";
    json += sdUsedMb();
    json += ",\"totalMb\":";
    json += sdTotalMb();
    json += ",\"files\":[";

    File root = SD_MMC.open("/");
    bool first = true;
    for (File entry = root.openNextFile(); entry; entry = root.openNextFile())
    {
        if (!first)
            json += ",";
        first = false;
        json += "\"";
        json += entry.name();
        json += "\"";
    }
    json += "]}";
    server.send(200, "application/json", json);
}

void handleDebugStarve()
{
    aquariumStarveOne();
    sendJson("{\"ok\":1}");
}

// OTA：浏览器把 .bin 作为 multipart 分片上传，逐片写进备用 app 分区。
void handleUpdateUpload()
{
    HTTPUpload &upload = server.upload();
    if (upload.status == UPLOAD_FILE_START)
    {
        const size_t size = upload.totalSize > 0 ? upload.totalSize : UPDATE_SIZE_UNKNOWN;
        Serial.printf("[OTA] start %s (%u bytes)\n", upload.filename.c_str(),
                      static_cast<unsigned>(upload.totalSize));
        if (!Update.begin(size))
            Update.printError(Serial);
    }
    else if (upload.status == UPLOAD_FILE_WRITE)
    {
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize)
            Update.printError(Serial);
    }
    else if (upload.status == UPLOAD_FILE_END)
    {
        if (Update.end(true))
            Serial.printf("[OTA] received %u bytes\n", static_cast<unsigned>(upload.totalSize));
        else
            Update.printError(Serial);
    }
}

void handleUpdateFinish()
{
    if (Update.hasError())
    {
        Serial.println("[OTA] failed, staying on current firmware");
        sendJson("{\"ok\":0,\"error\":\"update failed\"}");
        return;
    }
    sendJson("{\"ok\":1}");
    delay(300); // 让响应先发完
    ESP.restart();
}

String wifiReasonText(uint8_t reason)
{
    switch (reason)
    {
    case 201:
        return "找不到这个 WiFi（确认一下名字，且必须是 2.4GHz）";
    case 15:
    case 204:
    case 3:
    case 2:
        return "密码不对，或者路由器用了不兼容的加密方式";
    case 202:
        return "认证失败，密码可能错误";
    case 8:
    case 4:
        return "信号太弱，连接超时";
    default:
        return "连接失败（原因码 " + String(reason) + "）";
    }
}

void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t info)
{
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
        wifiReason = info.wifi_sta_disconnected.reason;
    else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP)
        wifiReason = 0;
}

void beginWifiAttempt()
{
    wifiState = WifiState::Connecting;
    wifiAttemptMs = millis();
    wifiReason = 0;
    wifiMessage[0] = 0;
}

void pollWifiState()
{
    if (wifiState != WifiState::Connecting)
        return;

    if (WiFi.status() == WL_CONNECTED)
    {
        wifiState = WifiState::Connected;
        snprintf(wifiMessage, sizeof(wifiMessage), "%s", WiFi.SSID().c_str());
        return;
    }

    if (millis() - wifiAttemptMs < WifiTimeoutMs)
        return;

    wifiState = WifiState::Failed;
    snprintf(wifiMessage, sizeof(wifiMessage), "%s", wifiReasonText(wifiReason).c_str());
}

void handleWifi()
{
    String ssid = server.arg("ssid");
    String pass = server.arg("pass");
    ssid.trim();

    if (ssid.isEmpty())
    {
        prefs.remove("ssid");
        prefs.remove("pass");
        WiFi.disconnect(true, false);
        WiFi.mode(WIFI_AP);
        wifiState = WifiState::Idle;
        wifiMessage[0] = 0;
        sendJson("{\"ok\":1,\"sta\":0}");
        return;
    }

    prefs.putString("ssid", ssid);
    prefs.putString("pass", pass);
    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());
    beginWifiAttempt();
    sendJson("{\"ok\":1,\"state\":1}");
}

void handleWifiState()
{
    const bool connected = WiFi.status() == WL_CONNECTED;
    String json = "{\"state\":";
    json += static_cast<uint8_t>(wifiState);
    json += ",\"msg\":\"";
    json += wifiMessage;
    json += "\",\"ip\":\"";
    json += connected ? WiFi.localIP().toString() : String();
    json += "\",\"rssi\":";
    json += connected ? WiFi.RSSI() : 0;
    json += "}";
    sendJson(json);
}

void handleReboot()
{
    sendJson("{\"ok\":1}");
    delay(200); // 让响应先发出去
    ESP.restart();
}

void handleNotFound()
{
    if (server.uri().startsWith("/api/"))
    {
        server.send(404, "text/plain", "not found");
        return;
    }
    // 强制门户：安卓连上热点后会自动弹到控制页。
    String target = "http://";
    target += WiFi.softAPIP().toString();
    target += "/";
    server.sendHeader("Location", target, true);
    server.send(302, "text/plain", "");
}
} // namespace

bool startWebUi()
{
    prefs.begin("fishnet", false);
    String ssid = prefs.getString("ssid", "");
    String pass = prefs.getString("pass", "");

    WiFi.mode(ssid.isEmpty() ? WIFI_AP : WIFI_AP_STA);
    if (!WiFi.softAP(AccessPointSsid, AccessPointPassword))
    {
        Serial.println("[NET] softAP failed");
        return false;
    }
    WiFi.setSleep(false); // 关掉省电，网页响应才跟手
    WiFi.onEvent(onWifiEvent);

    if (!ssid.isEmpty())
    {
        WiFi.begin(ssid.c_str(), pass.c_str());
        beginWifiAttempt();
    }

    dnsServer.start(53, "*", WiFi.softAPIP());

    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/api/feed", HTTP_GET, handleFeed);
    server.on("/api/scare", HTTP_GET, handleScare);
    server.on("/api/clear", HTTP_GET, handleClear);
    server.on("/api/release", HTTP_GET, handleRelease);
    server.on("/api/salvage", HTTP_GET, handleSalvage);
    server.on("/api/scene", HTTP_GET, handleScene);
    server.on("/api/sd", HTTP_GET, handleSdList);
    server.on("/api/wifi", HTTP_GET, handleWifi);
    server.on("/api/wifistate", HTTP_GET, handleWifiState);
    server.on("/api/reboot", HTTP_GET, handleReboot);
    server.on("/api/debug/starve", HTTP_GET, handleDebugStarve);
    server.on("/api/update", HTTP_POST, handleUpdateFinish, handleUpdateUpload);
    server.onNotFound(handleNotFound);
    server.begin();

    MDNS.begin(DeviceHostName);
    MDNS.addService("http", "tcp", 80);

    webReady = true;
    Serial.printf("[NET] ap=%s pass=%s ip=%s sta=%s\n", AccessPointSsid, AccessPointPassword,
                  WiFi.softAPIP().toString().c_str(), ssid.isEmpty() ? "off" : ssid.c_str());
    return true;
}

void pollWebUi()
{
    if (!webReady)
        return;
    dnsServer.processNextRequest();
    server.handleClient();
    pollWifiState();
}
