#include <WiFi.h>
#include <WebServer.h>
#include <EEPROM.h>
#include <HTTPClient.h>
#include <ArduinoJson.h> // Tambahkan library ArduinoJson di Arduino IDE

const int SENSOR_PINS[10] = {13, 12, 14, 27, 26, 25, 33, 32, 4, 19};
const int LEVEL_PERSEN[10] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100};

const char* vpsUrl = "http://202.155.91.64:3000/api/sync-data";
const char* vpsDashboardUrl = "http://202.155.91.64:3000/";

struct LogKonsumsi { 
  char label[10];
  int value;
};

LogKonsumsi historiChart[7] = { 
  {"Mon", 0}, {"Tue", 0}, {"Wed", 0}, {"Thu", 0}, 
  {"Fri", 0}, {"Sat", 0}, {"Sun", 0}
};

struct WifiConfig {
  char ssid[32];
  char pass[64];
};

WifiConfig confWifi;
int totalTankLiter = 5000; 
int currentLevel = 0;
int previousLevel = 0;
int todayConsumptionPercent = 0;
int indeksHariAktif = 0;
unsigned long lastRead = 0;
unsigned long waktuSatuHariMS = 86400000; 
unsigned long penandaWaktuHariBaru = 0;

enum WifiState { IDLE_STATE, CHECKING_STATE, SUCCESS_STATE, FAILED_STATE };
WifiState currentWifiState = IDLE_STATE;
String validatedIP = "0.0.0.0";

// ======================================
// KONFIGURASI TELEGRAM & ANTI-SPAM
// ======================================
const String TELEGRAM_BOT_TOKEN = "8391937366:AAEhA5RtBOTSd_YTW_aOJpeWZQOeyChm_qk"; // Token Anda

// Variabel ini akan OTOMATIS terupdate dari VPS secara dinamis
bool notifEnabled = true;             // DIUBAH: Langsung aktif tanpa nunggu VPS
int notifTriggerLevel = 20;           // Batas peringatan air (20% ke bawah)
String telegramChatID = "7100634606"; // DIUBAH: Langsung diisi Chat ID Anda yang valid
bool sudahKirimNotif = false;

WebServer server(80);

void loadData() {
  EEPROM.get(0, totalTankLiter);
  EEPROM.get(10, indeksHariAktif);
  EEPROM.get(50, historiChart);
  EEPROM.get(200, confWifi);
  
  if(totalTankLiter <= 0 || totalTankLiter > 100000) totalTankLiter = 5000;
  if(indeksHariAktif < 0 || indeksHariAktif > 6) indeksHariAktif = 0;
  if(historiChart[0].label[0] == 0 || (unsigned char)historiChart[0].label[0] == 0xFF) {
    const char* days[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    for(int i=0; i<7; i++) {
      strcpy(historiChart[i].label, days[i]);
      historiChart[i].value = 0;
    }
  }
}

void saveData() {
  EEPROM.put(0, totalTankLiter);
  EEPROM.put(10, indeksHariAktif);
  EEPROM.put(50, historiChart);
  EEPROM.commit();
}

void saveWifiConfig() {
  EEPROM.put(200, confWifi);
  EEPROM.commit();
}

void prosesMajuHari() { 
  indeksHariAktif = (indeksHariAktif + 1) % 7; 
  historiChart[indeksHariAktif].value = 0;     
  todayConsumptionPercent = 0;
  penandaWaktuHariBaru = millis();            
  saveData(); 
}

int bacaLevelStabil() {
  int levelTerdeteksi = 0;
  for (int i = 0; i < 10; i++) {
    if (digitalRead(SENSOR_PINS[i]) == LOW) {
      levelTerdeteksi = LEVEL_PERSEN[i];
    }
  }
  return levelTerdeteksi;
}

void kirimPesanTelegram(String chatID, String pesan) {
  if (WiFi.status() != WL_CONNECTED || chatID == "") return;

  HTTPClient http;
  String url = "https://api.telegram.org/bot" + TELEGRAM_BOT_TOKEN + "/sendMessage";
  
  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  // Membuat JSON payload untuk dikirim langsung ke Telegram API
  StaticJsonDocument<200> doc;
  doc["chat_id"] = chatID;
  doc["text"] = pesan;

  String requestBody;
  serializeJson(doc, requestBody);

  int httpResponseCode = http.POST(requestBody);
  
  if (httpResponseCode > 0) {
    Serial.print("[Telegram] Sukses terkirim, kode: ");
    Serial.println(httpResponseCode);
  } else {
    Serial.print("[Telegram] Gagal kirim! Error: ");
    Serial.println(http.errorToString(httpResponseCode).c_str());
  }
  http.end();
}

void kirimSeluruhDataKeVPS() {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  http.begin(vpsUrl);
  http.addHeader("Content-Type", "application/json");

  float todayLiter = (todayConsumptionPercent / 100.0) * totalTankLiter;
  if(todayLiter < 0) todayLiter = 0;
  int remainingWater = (int)((currentLevel / 100.0) * totalTankLiter);
  if(remainingWater < 0) remainingWater = 0;

  StaticJsonDocument<1500> doc;
  doc["wifiConnected"] = true;
  doc["activeSSID"] = WiFi.SSID();
  doc["currentLevel"] = currentLevel;
  doc["todayConsumption"] = (int)todayLiter;
  doc["remainingWater"] = remainingWater;
  doc["activeDayIndex"] = indeksHariAktif;
  doc["totalTankLiter"] = totalTankLiter;
  
  String wStateStr = "IDLE_STATE";
  if(currentWifiState == CHECKING_STATE) wStateStr = "CHECKING_STATE";
  if(currentWifiState == SUCCESS_STATE) wStateStr = "SUCCESS_STATE";
  if(currentWifiState == FAILED_STATE) wStateStr = "FAILED_STATE";
  doc["currentWifiState"] = wStateStr;

  JsonArray chartArr = doc.createNestedArray("chart");
  for(int i=0; i<7; i++) {
    JsonObject obj = chartArr.createNestedObject();
    obj["label"] = historiChart[i].label;
    obj["value"] = historiChart[i].value;
  }

  JsonArray bautArr = doc.createNestedArray("baut");
  for(int i=0; i<10; i++) {
    JsonObject obj = bautArr.createNestedObject();
    obj["name"] = "Baut " + String(LEVEL_PERSEN[i]) + "%";
    obj["status"] = (digitalRead(SENSOR_PINS[i]) == LOW);
  }

  String payload;
  serializeJson(doc, payload);

  int httpResponseCode = http.POST(payload);
  if (httpResponseCode > 0) {
    String response = http.getString();
    
    // === DEBUGGER: Cetak Mentah Respons dari VPS ===
    Serial.println("\n--- [VPS RAW RESPONSE] ---");
    Serial.println(response);
    Serial.println("--------------------------");
    
    StaticJsonDocument<500> resDoc;
    DeserializationError error = deserializeJson(resDoc, response);
    
    if (!error) {
      // === DINAMIS: PARSING KONFIGURASI NOTIFIKASI DARI RESPONS VPS ===
      if (resDoc.containsKey("notification")) {
        JsonObject notification = resDoc["notification"];
        
        // Ambil nilai lama untuk perbandingan log
        bool statusLama = notifEnabled;
        int triggerLama = notifTriggerLevel;
        String chatLama = telegramChatID;

        // Parsing dengan pengaman .as<T>() guna menghindari kegagalan tipe data
        notifEnabled = notification["enabled"].as<bool>();
        notifTriggerLevel = notification["triggerLevel"].as<int>();
        telegramChatID = notification["telegramTarget"].as<String>();

        // === PRINTER UTAMA: Cetak hasil konfigurasi baru ke Serial Monitor ===
        Serial.println("============ SINKRONISASI CONFIG NOTIF ============");
        Serial.printf("Status Notif  : %s -> %s\n", statusLama ? "AKTIF" : "MATI", notifEnabled ? "AKTIF" : "MATI");
        Serial.printf("Trigger Level : %d%% -> %d%%\n", triggerLama, notifTriggerLevel);
        Serial.print("Telegram Target Chat ID: "); Serial.print(chatLama); Serial.print(" -> "); Serial.println(telegramChatID);
        Serial.println("===================================================\n");
      }

      // Perintah dasar dari VPS lainnya
      if (resDoc.containsKey("commands")) {
        JsonArray commands = resDoc["commands"];
        for (JsonObject cmd : commands) {
          String action = cmd["action"].as<String>();
          if (action == "change_wifi") {
            String newSsid = cmd["value"].as<String>();
            String newPass = cmd["pass"].as<String>();
            currentWifiState = CHECKING_STATE;
            WiFi.disconnect();
            WiFi.begin(newSsid.c_str(), newPass.c_str());
          } 
          else if (action == "save_volume") {
            totalTankLiter = cmd["value"].as<int>();
            saveData();
          } 
          else if (action == "save_hari") {
            indeksHariAktif = cmd["value"].as<int>();
            saveData();
          } 
          else if (action == "next_day_sim") {
            prosesMajuHari();
          } 
          else if (action == "reset_graph") {
            for(int i=0; i<7; i++) historiChart[i].value = 0;
            todayConsumptionPercent = 0;
            saveData();
          }
        }
      }
    } else {
      Serial.print("[JSON Error] Gagal parsing data dari VPS: ");
      Serial.println(error.c_str());
    }
  } else {
    Serial.print("[HTTP Error] Gagal koneksi ke VPS, Kode HTTP: ");
    Serial.println(httpResponseCode);
  }
  http.end(); 
}

void handleRoot() {
  String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width, initial-scale=1.0'>";
  html += "<style>body{font-family:sans-serif; text-align:center; padding:20px; background:#f4f6f9;} .card{background:white; padding:20px; border-radius:8px; max-width:400px; margin:auto; box-shadow:0 2px 5px rgba(0,0,0,0.1);} input{width:90%; padding:10px; margin:10px 0; border:1px solid #ccc; border-radius:4px;} button{width:95%; padding:10px; background:#0288d1; color:white; border:none; border-radius:4px; font-size:16px; cursor:pointer;}</style>";
  html += "<title>ESP32 Wifi Setup</title></head><body><div class='card'>";
  html += "<h2>Konfigurasi Wi-Fi Tandon</h2>";
  if (WiFi.status() == WL_CONNECTED) {
    html += "<p style='color:green; font-weight:bold;'>✓ ESP32 Berhasil Terhubung!</p>";
    html += "<p>Mengarahkan Anda ke Cloud Dashboard VPS...</p>";
    html += "<script>setTimeout(function(){ window.location.href='" + String(vpsDashboardUrl) + "'; }, 2000);</script>";
    html += "<br><a href='" + String(vpsDashboardUrl) + "'><button style='background:#4caf50;'>Buka Dashboard</button></a>";
  } else if (currentWifiState == CHECKING_STATE) {
    html += "<p style='color:#f57c00; font-weight:bold;'>⌛ Sedang Memverifikasi & Menghubungkan...</p>";
    html += "<p>Mohon tunggu, Hotspot tetap menyala demi keamanan.</p>";
    html += "<script>setTimeout(function(){ window.location.reload(); }, 3000);</script>";
  } else {
    if (currentWifiState == FAILED_STATE) {
      html += "<p style='color:red; font-weight:bold;'>❌ Gagal Terhubung! Sinyal tidak ditemukan atau Password salah.</p>";
    }
    html += "<form action='/savewifi' method='POST'>";
    html += "Nama Wi-Fi (SSID):<br><input type='text' name='ssid' placeholder='Masukkan SSID' required><br>";
    html += "Password:<br><input type='password' name='pass' placeholder='Masukkan Password'><br><br>";
    html += "<button type='submit'>Simpan & Konfirmasi Koneksi</button>";
    html += "</form>";
  }
  html += "</div></body></html>";
  server.send(200, "text/html", html);
}

void handleSaveWifi() {
  if (server.hasArg("ssid")) {
    String reqSsid = server.arg("ssid");
    String reqPass = server.hasArg("pass") ? server.arg("pass") : "";

    reqSsid.toCharArray(confWifi.ssid, 32);
    reqPass.toCharArray(confWifi.pass, 64);
    
    WiFi.disconnect();
    WiFi.begin(confWifi.ssid, confWifi.pass);
    currentWifiState = CHECKING_STATE;

    String html = "<html><head><meta http-equiv='refresh' content='3;url=/'><meta name='viewport' content='width=device-width, initial-scale=1.0'></head><body style='text-align:center;font-family:sans-serif;padding-top:50px;'>";
    html += "<h3>Mencoba Menghubungkan...</h3><p>ESP32 sedang memverifikasi Wi-Fi <b>" + reqSsid + "</b>.</p></body></html>";
    server.send(200, "text/html", html);
  } else {
    server.send(400, "text/plain", "Bad Request");
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  
  EEPROM.begin(512);
  loadData();
  
  for (int i = 0; i < 10; i++) {
    pinMode(SENSOR_PINS[i], INPUT_PULLUP);
  }

  WiFi.mode(WIFI_AP_STA);
  WiFi.disconnect(true, true); 
  delay(200);
  WiFi.setAutoReconnect(false); 

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("ESP32_TANDON_SETUP", "");
  Serial.println("Hotspot Setup Aktif: ESP32_TANDON_SETUP");

  if (strlen(confWifi.ssid) > 0) {
    WiFi.begin(confWifi.ssid, confWifi.pass);
    currentWifiState = CHECKING_STATE;
    Serial.print("Mencoba menghubungkan berdasarkan data EEPROM: ");
    Serial.println(confWifi.ssid);
  } else {
    currentWifiState = IDLE_STATE;
  }

  server.on("/", handleRoot);
  server.on("/savewifi", HTTP_POST, handleSaveWifi);
  server.begin(); 

  currentLevel = bacaLevelStabil(); 
  previousLevel = currentLevel; 
  penandaWaktuHariBaru = millis();
}

void loop() { 
  server.handleClient();
  
  if (millis() - penandaWaktuHariBaru >= waktuSatuHariMS) { 
    prosesMajuHari();
  }

  if (millis() - lastRead > 3000) { 
    lastRead = millis(); 
    
    // 1. KONEKSI KE VPS TERLEBIH DAHULU UNTUK MENGAMBIL KONFIGURASI TERBARU (10%)
    if (WiFi.status() == WL_CONNECTED) {
      kirimSeluruhDataKeVPS();
    }
    
    // 2. BACA TINGKAT LEVEL AIR AKTUAL DARI SENSOR
    int levelTerbaca = bacaLevelStabil();
    if(levelTerbaca >= 0) currentLevel = levelTerbaca; 

    // Kalkulasi Logika Penurunan Konsumsi Air Aktual
    if (currentLevel < previousLevel) {
      int selisih = previousLevel - currentLevel;
      todayConsumptionPercent += selisih;
      historiChart[indeksHariAktif].value = (int)((todayConsumptionPercent / 100.0) * totalTankLiter);
      saveData();
    }

    // ==========================================================
    // 3. LOGIKA PEMICU TELEGRAM YANG SUDAH SINKRON DENGAN VPS
    // ==========================================================
    if (notifEnabled && telegramChatID != "" && telegramChatID != "0") {
      
      // Menggunakan '<=' agar jika air langsung drop ke 10%, notifikasi tetap aman terpicu
      if (currentLevel <= notifTriggerLevel && currentLevel > 0 && !sudahKirimNotif) {
        
        String pesanNotif = "🚨 PEMBERITAHUAN TANDON AIR 🚨\n\n";
        pesanNotif += "⚠️ Perhatian! Sisa air tandon saat ini menyentuh batas kritis: " + String(currentLevel) + "%\n";
        pesanNotif += "Mohon segera lakukan pengecekan atau pengisian tandon air.";

        kirimPesanTelegram(telegramChatID, pesanNotif);
        sudahKirimNotif = true;
        Serial.print("[Telegram] Peringatan dikirim berdasarkan setingan VPS ke Chat ID: ");
        Serial.println(telegramChatID);
      }
      
      // RESET LOCK: Jika air diisi kembali di atas batas trigger konfigurasi VPS
      if (currentLevel > notifTriggerLevel && sudahKirimNotif) {
        sudahKirimNotif = false;
        Serial.println("[Notifikasi] Level air kembali aman. Kunci anti-spam direset.");
      }
    }

    previousLevel = currentLevel;

    if (currentWifiState == CHECKING_STATE) { 
      if (WiFi.status() == WL_CONNECTED) { 
        validatedIP = WiFi.localIP().toString();
        currentWifiState = SUCCESS_STATE; 
        WiFi.mode(WIFI_STA); 
        saveWifiConfig();
        Serial.println("Wi-Fi Sukses Terhubung!");
      } else {
        static int hitungRTO = 0;
        hitungRTO++;
        if(hitungRTO > 10) { 
          currentWifiState = FAILED_STATE;
          WiFi.disconnect();
          delay(200);
          Serial.println("[Timeout] Gagal terkoneksi ke Wi-Fi baru!");
          hitungRTO = 0;
          
          loadData();
          if (strlen(confWifi.ssid) > 0) {
            Serial.print("Menghubungkan kembali ke Wi-Fi lama: ");
            Serial.println(confWifi.ssid);
            WiFi.begin(confWifi.ssid, confWifi.pass);
          }
        }
      }
    }
  }
}