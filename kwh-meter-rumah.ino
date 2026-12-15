#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <SPI.h>
#include <SD.h>
#include <PZEM004Tv30.h>
#include <SoftwareSerial.h>
#include <time.h>

// ==========================================
// 1. PENGATURAN WIFI & PIN (SESUAIKAN DENGAN ALAT DI RUMAH)
// ==========================================
const char* ssid     = "NAMA_WIFI_RUMAH";
const char* password = "PASSWORD_WIFI_RUMAH";

#define PZEM_RX_PIN D1  // Hubungkan ke TX PZEM-004T
#define PZEM_TX_PIN D2  // Hubungkan ke RX PZEM-004T
#define SD_CS_PIN   D8  // Pin CS Modul MicroSD (SCK=D5, MISO=D6, MOSI=D7)

SoftwareSerial pzemSW(PZEM_RX_PIN, PZEM_TX_PIN);
PZEM004Tv30 pzem(pzemSW);
ESP8266WebServer server(80);

// Variabel Data Listrik & Pascabayar
float voltage = 0, current = 0, power = 0, energy = 0, frequency = 0, pf = 0;
float offsetKwh = 23.019;   // Angka meter awal bulan (kWh)
float tarifKwh  = 1352.0;   // Tarif dasar listrik (Rp/kWh)
bool sdReady    = false;

unsigned long lastReadMs = 0;
unsigned long lastLogMs  = 0;
const unsigned long LOG_INTERVAL = 300000; // Rekam ke SD Card tiap 5 menit

// ==========================================
// 2. BACA & SIMPAN PENGATURAN KE SD CARD
// ==========================================
void saveSettings() {
  if (!sdReady) return;
  if (SD.exists("/config.txt")) SD.remove("/config.txt");
  File f = SD.open("/config.txt", FILE_WRITE);
  if (f) {
    f.println(offsetKwh, 3);
    f.println(tarifKwh, 2);
    f.close();
  }
}

void loadSettings() {
  if (!sdReady) return;
  if (SD.exists("/config.txt")) {
    File f = SD.open("/config.txt", FILE_READ);
    if (f) {
      String sOffset = f.readStringUntil('\n');
      String sTarif  = f.readStringUntil('\n');
      if (sOffset.length() > 0) offsetKwh = sOffset.toFloat();
      if (sTarif.length() > 0)  tarifKwh  = sTarif.toFloat();
      f.close();
    }
  } else {
    saveSettings();
  }
}

String getTimestamp() {
  time_t now = time(nullptr);
  if (now < 100000) return "Waktu Belum Sinkron";
  struct tm* t = localtime(&now);
  char buf[25];
  sprintf(buf, "%04d-%02d-%02d %02d:%02d", t->tm_year + 1900, t->tm_mon + 1, t->tm_mday, t->tm_hour, t->tm_min);
  return String(buf);
}

void appendLogCSV() {
  if (!sdReady || isnan(energy)) return;
  float kwhBulan = max(0.0f, energy - offsetKwh);
  long biayaRp   = round(kwhBulan * tarifKwh);

  bool isNew = !SD.exists("/log_listrik.csv");
  File f = SD.open("/log_listrik.csv", FILE_WRITE);
  if (f) {
    if (isNew) {
      f.println("Waktu,Tegangan(V),Arus(A),Daya(W),kWh_Meter,kWh_Bulan_Ini,Estimasi_Tagihan(Rp)");
    }
    f.printf("%s,%.1f,%.2f,%.0f,%.3f,%.3f,%ld\n",
             getTimestamp().c_str(), voltage, current, power, energy, kwhBulan, biayaRp);
    f.close();
  }
}

// ==========================================
// 3. HALAMAN WEB DASHBOARD HTML PASCABAYAR
// ==========================================
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="id">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>kWhMeterRumah — Pascabayar SD Card</title>
<style>
  *{box-sizing:border-box;margin:0;padding:0;font-family:'Segoe UI',Roboto,Arial,sans-serif}
  body{background:#f4f6f9;color:#222}
  .topbar{background:#c61c1c;color:#fff;font-size:12px;padding:7px 5%;display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px}
  .topbar a, .topbar button{background:rgba(255,255,255,.15);border:1px solid rgba(255,255,255,.35);color:#fff;padding:3px 10px;border-radius:4px;text-decoration:none;cursor:pointer;font-size:11px;font-weight:600}
  .header{background:#fff;padding:14px 5%;display:flex;justify-content:space-between;align-items:center;border-bottom:1px solid #e2e6ec;flex-wrap:wrap;gap:10px}
  .brand h1{color:#c61c1c;font-size:22px;font-weight:800;letter-spacing:-.5px}
  .brand small{color:#666;font-size:12px}
  .nav{display:flex;gap:14px;font-size:13px;font-weight:700;color:#333}
  .hero{background:linear-gradient(110deg,#4f46e5 0%,#7c3aed 55%,#9333ea 100%);color:#fff;padding:26px 5%;display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:20px}
  .hero-badge{background:#fef9c3;color:#1e1b4b;padding:20px 24px;border-radius:12px;min-width:240px;box-shadow:0 8px 20px rgba(0,0,0,.18);position:relative}
  .hero-badge .tag{position:absolute;bottom:-10px;left:16px;background:#c61c1c;color:#fff;font-size:11px;font-weight:700;padding:4px 10px;border-radius:20px}
  .hero-badge small{font-size:12px;font-weight:700;color:#4338ca;text-transform:uppercase}
  .hero-badge .rp{font-size:32px;font-weight:800;margin:6px 0;color:#111}
  .hero-info{flex:1;min-width:250px;font-size:14px;line-height:1.75}
  .hero-action{text-align:right}
  .btn-reset{background:#c61c1c;color:#fff;border:2px solid #fff;padding:12px 22px;border-radius:25px;font-weight:700;font-size:13px;cursor:pointer;box-shadow:0 4px 12px rgba(0,0,0,.2)}
  .btn-reset:hover{background:#a51414}
  .container{padding:24px 5%}
  .sec-title{text-align:center;font-size:18px;font-weight:700;margin-bottom:18px;padding-bottom:8px;border-bottom:2px solid #c61c1c;display:inline-block}
  .title-wrap{text-align:center}
  .grid{display:grid;grid-template-columns:repeat(6,1fr);gap:14px}
  .card{background:#fff;border:1px solid #e2e6ec;border-radius:8px;padding:14px;text-align:center;box-shadow:0 2px 6px rgba(0,0,0,.04);position:relative}
  .pill{position:absolute;top:10px;right:10px;background:#263238;color:#fff;font-size:10px;padding:2px 7px;border-radius:4px;font-weight:700}
  .icon{font-size:30px;margin:14px 0 8px}
  .label{font-size:12px;font-weight:700;color:#555;text-transform:uppercase}
  .val{font-size:21px;font-weight:800;color:#c61c1c;margin:6px 0}
  .sub{font-size:11px;color:#16a34a;font-weight:600;margin-bottom:12px}
  .card-btn{background:#c61c1c;color:#fff;border:none;width:100%;padding:7px;border-radius:4px;font-size:11px;font-weight:700}
  @media(max-width:1024px){.grid{grid-template-columns:repeat(3,1fr)}}
  @media(max-width:600px){.grid{grid-template-columns:repeat(2,1fr)}.hero{text-align:center;justify-content:center}.hero-action{text-align:center;width:100%}}
</style>
</head>
<body>
  <div class="topbar">
    <div>● <b>ESP8266 ONLINE</b> &nbsp;|&nbsp; SD CARD: <b id="sdStatus">CEK...</b></div>
    <div>
      <button onclick="aturTarif()">⚙ ATUR TARIF</button>
      <a href="/download">⬇ UNDUH EXCEL (.CSV)</a>
    </div>
  </div>

  <div class="header">
    <div class="brand">
      <h1>⚡ kWhMeterRumah</h1>
      <small>Monitoring Listrik Pascabayar & Penyimpanan SD Card</small>
    </div>
    <div class="nav">
      <span>MONITOR LIVE</span>
      <span>•</span>
      <span id="jam">--:--</span>
    </div>
  </div>

  <div class="hero">
    <div class="hero-badge">
      <small>Estimasi Tagihan Bulan Ini</small>
      <div class="rp" id="biaya">Rp 0</div>
      <div style="font-size:13px;font-weight:700;color:#333">Terpakai: <span id="kwhBulan">0.000</span> kWh</div>
      <div class="tag">PASCABAYAR</div>
    </div>
    <div class="hero-info">
      <h2 style="font-size:20px;margin-bottom:6px">RINGKASAN PEMAKAIAN BULAN BERJALAN</h2>
      <div>• <b>Tarif Dasar PLN :</b> Rp <span id="tarif">1352</span> / kWh</div>
      <div>• <b>Angka Awal Bulan :</b> <span id="offset">0.000</span> kWh</div>
      <div>• <b>Biaya Saat Ini :</b> Rp <span id="rpJam">0</span> / jam (berdasarkan beban aktif)</div>
    </div>
    <div class="hero-action">
      <button class="btn-reset" onclick="resetBulan()">🔄 RESET AWAL BULAN (NOL) ▶</button>
    </div>
  </div>

  <div class="container">
    <div class="title-wrap"><div class="sec-title">Parameter Sensor PZEM-004T — Live Monitoring</div></div>
    <div class="grid">
      <div class="card"><span class="pill">LIVE</span><div class="icon">⚡</div><div class="label">Tegangan</div><div class="val" id="v">0.0 V</div><div class="sub">Jaringan PLN</div><button class="card-btn">VOLTASE</button></div>
      <div class="card"><span class="pill">LIVE</span><div class="icon">🔌</div><div class="label">Arus Listrik</div><div class="val" id="a">0.00 A</div><div class="sub" id="beban">Beban 0%</div><button class="card-btn">AMPERE</button></div>
      <div class="card"><span class="pill">LIVE</span><div class="icon">💡</div><div class="label">Daya Aktif</div><div class="val" id="w">0 W</div><div class="sub">Konsumsi Real-Time</div><button class="card-btn">WATT</button></div>
      <div class="card"><span class="pill">TOTAL</span><div class="icon">📊</div><div class="label">kWh Meter</div><div class="val" id="kwh">0.00 kWh</div><div class="sub">Akumulasi EEPROM</div><button class="card-btn">ENERGI</button></div>
      <div class="card"><span class="pill">50 Hz</span><div class="icon">〰️</div><div class="label">Frekuensi</div><div class="val" id="hz">0.0 Hz</div><div class="sub">Stabilitas Gelombang</div><button class="card-btn">HERTZ</button></div>
      <div class="card"><span class="pill">PF</span><div class="icon">⚙️</div><div class="label">Faktor Daya</div><div class="val" id="pf">0.00</div><div class="sub">Cos Phi Beban</div><button class="card-btn">EFISIENSI</button></div>
    </div>
  </div>

<script>
function updateData(){
  fetch('/api/data').then(r=>r.json()).then(d=>{
    document.getElementById('sdStatus').innerText = d.sd ? 'AKTIF (TERPASANG)' : 'TIDAK TERDETEKSI';
    document.getElementById('v').innerText = d.v.toFixed(1) + ' V';
    document.getElementById('a').innerText = d.a.toFixed(2) + ' A';
    document.getElementById('w').innerText = Math.round(d.w) + ' W';
    document.getElementById('kwh').innerText = d.kwh.toFixed(3) + ' kWh';
    document.getElementById('hz').innerText = d.hz.toFixed(1) + ' Hz';
    document.getElementById('pf').innerText = d.pf.toFixed(2);
    document.getElementById('kwhBulan').innerText = d.kwhBulan.toFixed(3);
    document.getElementById('biaya').innerText = 'Rp ' + d.biaya.toLocaleString('id-ID');
    document.getElementById('tarif').innerText = d.tarif.toLocaleString('id-ID');
    document.getElementById('offset').innerText = d.offset.toFixed(3);
    document.getElementById('rpJam').innerText = Math.round((d.w/1000)*d.tarif).toLocaleString('id-ID');
    document.getElementById('beban').innerText = 'Beban ' + Math.round((d.w/900)*100) + '%';
    document.getElementById('jam').innerText = d.waktu;
  });
}
function resetBulan(){
  if(confirm('Reset hitungan tagihan bulan ini ke Rp 0 sekarang?')){
    fetch('/api/reset').then(()=>{ alert('Berhasil di-reset ke Rp 0!'); updateData(); });
  }
}
function aturTarif(){
  let t = prompt('Masukkan tarif listrik per kWh (Rp):', document.getElementById('tarif').innerText.replace(/\./g,''));
  if(t && !isNaN(t)){
    fetch('/api/tarif?val=' + t).then(()=>{ alert('Tarif berhasil disimpan ke SD Card!'); updateData(); });
  }
}
setInterval(updateData, 3000);
updateData();
</script>
</body>
</html>
)rawliteral";

// ==========================================
// 4. SETUP & LOOP UTAMA
// ==========================================
void setup() {
  Serial.begin(115200);

  if (SD.begin(SD_CS_PIN)) {
    sdReady = true;
    Serial.println("SD Card berhasil terbaca!");
    loadSettings();
  } else {
    Serial.println("SD Card gagal/belum terpasang.");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nIP Address Dashboard: http://" + WiFi.localIP().toString());

  configTime(7 * 3600, 0, "pool.ntp.org", "id.pool.ntp.org");

  server.on("/", []() { server.send_P(200, "text/html", INDEX_HTML); });

  server.on("/api/data", []() {
    float kwhBulan = isnan(energy) ? 0 : max(0.0f, energy - offsetKwh);
    long biaya = round(kwhBulan * tarifKwh);
    String json = "{";
    json += "\"sd\":" + String(sdReady ? "true" : "false") + ",";
    json += "\"v\":" + String(isnan(voltage) ? 0 : voltage, 1) + ",";
    json += "\"a\":" + String(isnan(current) ? 0 : current, 2) + ",";
    json += "\"w\":" + String(isnan(power) ? 0 : power, 1) + ",";
    json += "\"kwh\":" + String(isnan(energy) ? 0 : energy, 3) + ",";
    json += "\"hz\":" + String(isnan(frequency) ? 0 : frequency, 1) + ",";
    json += "\"pf\":" + String(isnan(pf) ? 0 : pf, 2) + ",";
    json += "\"kwhBulan\":" + String(kwhBulan, 3) + ",";
    json += "\"biaya\":" + String(biaya) + ",";
    json += "\"tarif\":" + String(tarifKwh, 0) + ",";
    json += "\"offset\":" + String(offsetKwh, 3) + ",";
    json += "\"waktu\":\"" + getTimestamp() + "\"";
    json += "}";
    server.send(200, "application/json", json);
  });

  server.on("/api/reset", []() {
    if (!isnan(energy)) {
      offsetKwh = energy;
      saveSettings();
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/api/tarif", []() {
    if (server.hasArg("val")) {
      tarifKwh = server.arg("val").toFloat();
      saveSettings();
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/download", []() {
    if (sdReady && SD.exists("/log_listrik.csv")) {
      File f = SD.open("/log_listrik.csv", FILE_READ);
      server.streamFile(f, "text/csv");
      f.close();
    } else {
      server.send(200, "text/plain", "SD Card belum siap atau file log belum terbentuk.");
    }
  });

  server.begin();
}

void loop() {
  server.handleClient();

  if (millis() - lastReadMs >= 2000) {
    lastReadMs = millis();
    voltage   = pzem.voltage();
    current   = pzem.current();
    power     = pzem.power();
    energy    = pzem.energy();
    frequency = pzem.frequency();
    pf        = pzem.pf();
  }

  if (millis() - lastLogMs >= LOG_INTERVAL) {
    lastLogMs = millis();
    appendLogCSV();
  }
}
