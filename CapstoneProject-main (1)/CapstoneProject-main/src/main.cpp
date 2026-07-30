#define TINY_GSM_MODEM_SIM800
#define TINY_GSM_RX_BUFFER 1024

#include <Arduino.h>
#include <TinyGPS++.h>
#include <HardwareSerial.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WiFiMulti.h>
#include <TinyGsmClient.h>
#include <ArduinoHttpClient.h>

// ==========================================
// Konfigurasi Hardware & Pinout
// ==========================================
// Modul GPS (UART2)
#define GPS_RX 16        // Pin RX2 ESP32 (GPIO16) -> Terhubung ke TX Modul GPS
#define GPS_TX 17        // Pin TX2 ESP32 (GPIO17) -> Terhubung ke RX Modul GPS

// Modul SIM800L v2 (UART1)
#define SIM800_RX 27     // Pin RX ESP32 (GPIO27) -> Terhubung ke TX Modul SIM800L
#define SIM800_TX 26     // Pin TX ESP32 (GPIO26) -> Terhubung ke RX Modul SIM800L

#define SOS_BUTTON_PIN 4 // GPIO4 untuk tombol SOS (Active LOW, internal pullup)

// ==========================================
// Konfigurasi SMS & Telepon (SIM800L)
// ==========================================
// ⚠️ MASUKKAN NOMOR HP PENERIMA SMS DI SINI (Gunakan format +62)
const String targetPhoneNumber = "+6287841376857";

// APN Kartu SIM (by.U / Telkomsel)
const char apn[] = "byu";
const char gprsUser[] = "";
const char gprsPass[] = "";

// ==========================================
// Konfigurasi Telegram Bot & Proxy Gateway
// ==========================================
const String botToken = "8966064125:AAHaADKbiEpVvb59wAbxSWUAzEY-mk70_-s";
const String chatId = "6817673769";
const String telegramApiUrl = "https://api.telegram.org/bot" + botToken;
String telegramProxyUrl = "https://script.google.com/macros/s/AKfycbwY-RMePnayxLihUVAv3_aX0z7PNs4W-uZvPOXGM7U1Mct5rIbsO1aDQ8rtpthlyiobfQ/exec";

// ==========================================
// Konfigurasi Zona Aman (Geofencing)
// ==========================================
double HOME_LAT = 0.0;           // Akan di-set otomatis saat lokasi GPS pertama fix
double HOME_LNG = 0.0;           // Akan di-set otomatis saat lokasi GPS pertama fix
bool isHomeSet = false;          // Flag untuk menandai apakah rumah sudah ditentukan
double SAFE_ZONE_RADIUS = 200.0; // Default radius zona aman dalam meter

// ==========================================
// Konfigurasi & Struktur Data Linimasa (Timeline)
// ==========================================
struct TimelinePoint {
  double lat;
  double lng;
  int hour;
  int minute;
  int second;
  bool validTime;
};

const int MAX_TIMELINE_POINTS = 10; // Menyimpan 10 titik lokasi riwayat perjalanan
TimelinePoint timelineList[MAX_TIMELINE_POINTS];
int timelineCount = 0;
bool timelineActive = true;         // Control On/Off pencatatan linimasa
unsigned long lastTimelineRecord = 0;
const unsigned long TIMELINE_INTERVAL = 180000; // Catat titik baru tiap 3 menit (180.000 ms)

// ==========================================
// Objek & Pustaka
// ==========================================
TinyGPSPlus gps;
HardwareSerial GPSSerial(2); // Menggunakan UART2 ESP32 untuk GPS

HardwareSerial SIMSerial(1); // Menggunakan UART1 ESP32 untuk SIM800L
TinyGsm modem(SIMSerial);
TinyGsmClientSecure simClient(modem);

WiFiMulti wifiMulti;
bool isGprsConnected = false;

// ==========================================
// Variabel Tracking & Pewaktu
// ==========================================
bool startupMessageSent = false;
bool inSafeZone = true;
bool zoneAlertSent = false;
bool wasWifiConnected = false;
unsigned long lastWifiCheck = 0;
unsigned long lastCommandCheck = 0;
unsigned long lastZoneAlert = 0;
unsigned long lastUpdateId = 0;
unsigned long lastSerialPrint = 0;

const unsigned long COMMAND_CHECK_INTERVAL = 5000; // Cek Telegram tiap 5 detik
const unsigned long ZONE_ALERT_INTERVAL = 15000;   // Alert luar zona aman tiap 15 detik

// Variabel Tombol & Mode SOS
bool lastSosButtonState = HIGH;
unsigned long lastDebounceTime = 0;
const unsigned long debounceDelay = 50;    // 50 ms debounce
bool sosActive = false;
unsigned long sosStartTime = 0;
const unsigned long SOS_DURATION = 180000; // 3 menit
const unsigned long SOS_INTERVAL = 10000;  // Kirim update tiap 10 detik
unsigned long lastSosMessage = 0;

// Prototipe Fungsi
void sendSMSNotification(String smsMessage);
void checkIncomingSMS();
void initSIM800GPRS();
void sendTelegramMessage(String message);
void sendTelegramSIM800Message(String message);
void sendLocationToTelegram();
void sendTimelineToTelegram();
void displayGPSInfo();
void checkSafeZone();
void recordTimelinePoint();
double calculateDistance(double lat1, double lng1, double lat2, double lng2);
String formatDistance(double meters);
void handleTelegramCommands();
String getUpdates();
void processCommand(String command);

void setup()
{
  // 1. Inisialisasi Serial Monitor
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n==================================================");
  Serial.println(" ESP32 GPS Tracker + SIM800L (SMS & WiFi) ");
  Serial.println("==================================================");

  // 2. Inisialisasi Modul GPS (UART2)
  Serial.println("\n[1/4] Inisialisasi Serial GPS:");
  Serial.println("  • TX GPS  --> GPIO16 (RX2 ESP32)");
  Serial.println("  • RX GPS  --> GPIO17 (TX2 ESP32)");
  GPSSerial.begin(9600, SERIAL_8N1, GPS_RX, GPS_TX);
  Serial.println("✅ Serial GPS Aktif (Baudrate 9600)");

  // 3. Inisialisasi Tombol SOS
  pinMode(SOS_BUTTON_PIN, INPUT_PULLUP);

  // 4. Konfigurasi Multi-WiFi (Timeout 6 Detik)
  Serial.println("\n[2/4] Menghubungkan ke WiFi...");
  wifiMulti.addAP("Samsung", "tidakada");
  wifiMulti.addAP("POCO X3 Pro", "123456789");
  wifiMulti.addAP("aku", "12345678");
  wifiMulti.addAP("dev", "frahestu");
  wifiMulti.addAP("UPB", "kompetitif1");

  int wifiRetry = 0;
  while (wifiMulti.run() != WL_CONNECTED && wifiRetry < 12)
  {
    delay(500);
    Serial.print(".");
    while (GPSSerial.available() > 0) { gps.encode(GPSSerial.read()); }
    wifiRetry++;
  }
  
  if (WiFi.status() == WL_CONNECTED)
  {
    wasWifiConnected = true;
    Serial.println("\n✅ WiFi terhubung!");
    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());
  }
  else
  {
    wasWifiConnected = false;
    Serial.println("\n⚠️ WiFi Tidak Terhubung! Sistem akan menggunakan Mode SMS SIM800L.");
  }

  // 5. Inisialisasi Modul SIM800L v2 (UART1)
  Serial.println("\n[3/4] Inisialisasi Modul SIM800L v2 (Baudrate 9600):");
  Serial.println("  • TX SIM800L --> GPIO27 (RX ESP32)");
  Serial.println("  • RX SIM800L --> GPIO26 (TX ESP32)");
  SIMSerial.begin(9600, SERIAL_8N1, SIM800_RX, SIM800_TX);
  delay(500);

  if (modem.restart())
  {
    Serial.println("✅ SIM800L Terdeteksi!");
    String modemInfo = modem.getModemInfo();
    Serial.println("Modem Info: " + modemInfo);
  }
  else
  {
    Serial.println("⚠️ SIM800L Tidak Merespon! Periksa koneksi kabel/daya SIM800L.");
  }

  Serial.println("\n[4/4] Inisialisasi Sistem Selesai!");
  Serial.println("==================================================\n");

  // Kirim notifikasi boot awal via WiFi (Telegram) atau SMS
  String bootMsg = "🤖 ESP32 GPS Tracker Berhasil Menyala!\n";
  bootMsg += "🌐 Status Koneksi: " + String(WiFi.status() == WL_CONNECTED ? "✅ WiFi Terhubung" : "📱 Mode SMS SIM800L") + "\n";
  bootMsg += "📍 Status GPS: ⏳ Menunggu Lock Satelit...";
  
  if (WiFi.status() == WL_CONNECTED) {
    sendTelegramMessage(bootMsg);
  } else {
    sendSMSNotification(bootMsg);
  }
}

void sendSMSNotification(String smsMessage)
{
  if (targetPhoneNumber == "" || targetPhoneNumber.length() < 10 || targetPhoneNumber == "+6281234567890")
  {
    Serial.println("⚠️ [SMS] Silakan ubah `targetPhoneNumber` di main.cpp dengan Nomor HP Anda!");
    return;
  }

  Serial.println("📱 [SMS] Mengirim SMS ke " + targetPhoneNumber + "...");
  if (modem.sendSMS(targetPhoneNumber, smsMessage))
  {
    Serial.println("✅ [SMS] SMS Berhasil Terkirim!");
  }
  else
  {
    Serial.println("❌ [SMS] Gagal mengirim SMS! Periksa pulsa / nomor HP.");
  }
}

void initSIM800GPRS()
{
  Serial.println("🌐 [SIM800L] Menghubungkan ke Jaringan Seluler (by.U)...");
  if (!modem.waitForNetwork(10000L))
  {
    Serial.println("❌ [SIM800L] Gagal menemukan jaringan seluler!");
    isGprsConnected = false;
    return;
  }
  Serial.println("✅ [SIM800L] Jaringan Seluler Terdeteksi!");

  if (!modem.gprsConnect(apn, gprsUser, gprsPass))
  {
    Serial.println("❌ [SIM800L] Gagal terhubung ke GPRS APN: byu");
    isGprsConnected = false;
    return;
  }
  Serial.println("✅ [SIM800L] GPRS Berhasil Terhubung! IP: " + modem.getLocalIP());
  isGprsConnected = true;
}

void loop()
{
  // ----------------------------------------------------
  // A. Pembacaan Data Stream dari Modul GPS
  // ----------------------------------------------------
  while (GPSSerial.available() > 0)
  {
    gps.encode(GPSSerial.read());
  }

  // Auto-set Rumah pada sinyal Fix GPS pertama kali jika belum di-set
  if (!isHomeSet && gps.location.isValid())
  {
    HOME_LAT = gps.location.lat();
    HOME_LNG = gps.location.lng();
    isHomeSet = true;
    Serial.println("🏠 [AUTO-SET] Lokasi awal perangkat otomatis dijadikan Koordinat Rumah!");
  }

  // Pencatatan Otomatis Titik Linimasa (Setiap 3 Menit jika aktif)
  if (timelineActive && gps.location.isValid() && (millis() - lastTimelineRecord >= TIMELINE_INTERVAL || timelineCount == 0))
  {
    recordTimelinePoint();
  }

  // ----------------------------------------------------
  // B. Tampilkan Informasi GPS & Cek Zona Aman (Tiap 1 Detik)
  // ----------------------------------------------------
  if (millis() - lastSerialPrint >= 1000)
  {
    lastSerialPrint = millis();

    // Diagnostik Koneksi Kabel GPS
    if (millis() > 5000 && gps.charsProcessed() < 10)
    {
      Serial.println("⚠️ WARNING: Modul GPS tidak mengirim data serial! Periksa TX/RX.");
    }
    else
    {
      displayGPSInfo();
      checkSafeZone();
    }

    // Kirim pesan startup ketika GPS pertama kali fix
    if (!startupMessageSent && gps.location.isValid())
    {
      String startupMsg = "🚀 ESP32 GPS Tracker Telah Aktif!\n";
      startupMsg += "📍 GPS Fix Berhasil Diperoleh!\n";
      startupMsg += "📡 Satelit: " + String(gps.satellites.value()) + "\n";
      startupMsg += "🏠 Rumah: " + String(HOME_LAT, 6) + ", " + String(HOME_LNG, 6) + "\n";
      startupMsg += "📏 Radius Aman: " + formatDistance(SAFE_ZONE_RADIUS);
      
      if (WiFi.status() == WL_CONNECTED) {
        sendTelegramMessage(startupMsg);
      } else {
        String smsMaps = startupMsg + "\n🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(HOME_LAT, 6) + "," + String(HOME_LNG, 6);
        sendSMSNotification(smsMaps);
      }
      startupMessageSent = true;
    }
  }

  // ----------------------------------------------------
  // C. Logika Penanganan Tombol SOS Fisik
  // ----------------------------------------------------
  int sosButtonState = digitalRead(SOS_BUTTON_PIN);
  if (sosButtonState != lastSosButtonState)
  {
    lastDebounceTime = millis();
    lastSosButtonState = sosButtonState;
  }

  if (sosButtonState == LOW && (millis() - lastDebounceTime) > debounceDelay)
  {
    if (!sosActive)
    {
      sosActive = true;
      sosStartTime = millis();
      lastSosMessage = 0; // Reset agar pesan dikirim segera

      String sosAlert = "🚨 DARURAT! TOMBOL SOS DITEKAN!\n";
      if (gps.location.isValid()) {
        sosAlert += "📍 Lokasi: " + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6) + "\n";
        sosAlert += "🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      } else {
        sosAlert += "📍 Lokasi: Menunggu Lock GPS...";
      }

      if (WiFi.status() == WL_CONNECTED) {
        sendTelegramMessage("🚨 MODE SOS DIAKTIFKAN!");
        sendLocationToTelegram();
      }
      sendSMSNotification(sosAlert);
    }
    else
    {
      sosActive = false;
      String sosEnd = "✅ Mode SOS dihentikan secara manual.\n";
      if (gps.location.isValid()) {
        sosEnd += "📍 Lokasi Terakhir:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      }
      if (WiFi.status() == WL_CONNECTED) {
        sendTelegramMessage(sosEnd);
        sendLocationToTelegram();
      }
      sendSMSNotification(sosEnd);
    }
    lastDebounceTime = millis() + 500;
  }

  // ----------------------------------------------------
  // D. Eksekusi Pengiriman Pesan Darurat Mode SOS (Durasi 3 Menit)
  // ----------------------------------------------------
  if (sosActive)
  {
    unsigned long currentTime = millis();
    unsigned long elapsedTime = currentTime - sosStartTime;

    if (elapsedTime <= SOS_DURATION)
    {
      if (currentTime - lastSosMessage >= SOS_INTERVAL)
      {
        int messageCount = (elapsedTime / SOS_INTERVAL) + 1;
        int remainingSeconds = (SOS_DURATION - elapsedTime) / 1000;

        String sosMessage = "🚨 SOS DARURAT! (Pesan ke-" + String(messageCount) + ")\n";
        sosMessage += "⏰ Sisa SOS: " + String(remainingSeconds) + " dtk\n";
        if (gps.location.isValid()) {
          sosMessage += "🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
        }

        if (WiFi.status() == WL_CONNECTED) {
          sendTelegramMessage(sosMessage);
          sendLocationToTelegram();
        }
        sendSMSNotification(sosMessage);
        lastSosMessage = currentTime;
      }
    }
    else
    {
      sosActive = false;
      String endMsg = "✅ Durasi 3 menit SOS telah selesai.\n";
      if (gps.location.isValid()) {
        endMsg += "📍 Lokasi Terakhir:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      }
      if (WiFi.status() == WL_CONNECTED) {
        sendTelegramMessage(endMsg);
        sendLocationToTelegram();
      }
      sendSMSNotification(endMsg);
    }
  }

  // ----------------------------------------------------
  // E. Cek & Proses Perintah SMS / Telegram
  // ----------------------------------------------------
  checkIncomingSMS();

  if (WiFi.status() == WL_CONNECTED && millis() - lastCommandCheck >= COMMAND_CHECK_INTERVAL)
  {
    handleTelegramCommands();
    lastCommandCheck = millis();
  }

  // ----------------------------------------------------
  // F. Deteksi Otomatis Perubahan Koneksi (Auto Switch WiFi <-> SIM800L SMS)
  // ----------------------------------------------------
  if (millis() - lastWifiCheck >= 3000)
  {
    lastWifiCheck = millis();
    uint8_t currentWifiStatus = wifiMulti.run();

    if (currentWifiStatus == WL_CONNECTED && !wasWifiConnected)
    {
      wasWifiConnected = true;
      Serial.println("\n📶 [AUTO-SWITCH] WiFi terhubung! Mode pelacakan beralih ke Telegram.");
      sendTelegramMessage("📶 Perangkat terhubung kembali ke WiFi! Mode pelacakan beralih ke Telegram.");
    }
    else if (currentWifiStatus != WL_CONNECTED && wasWifiConnected)
    {
      wasWifiConnected = false;
      Serial.println("\n⚠️ [AUTO-SWITCH] WiFi terputus! Mode pelacakan beralih ke SIM800L (SMS).");
      
      String switchSms = "⚠️ WiFi terputus! Mode pelacakan otomatis beralih ke SMS.\n";
      if (gps.location.isValid()) {
        switchSms += "📍 Lokasi GPS Terkini:\n";
        switchSms += "https://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      } else {
        switchSms += "📍 Lokasi: Menunggu Lock Satelit...";
      }
      sendSMSNotification(switchSms);
    }
  }
}

// ==========================================
// Implementasi Penanganan SMS Masuk
// ==========================================
unsigned long lastSmsCheckTime = 0;

void checkIncomingSMS()
{
  if (millis() - lastSmsCheckTime < 3000) return; // Cek SMS tiap 3 detik
  lastSmsCheckTime = millis();

  // Bersihkan buffer serial SMS masukan jika ada balasan SMS
  if (SIMSerial.available() > 0)
  {
    String smsData = "";
    while (SIMSerial.available() > 0)
    {
      smsData += (char)SIMSerial.read();
    }
    
    smsData.toUpperCase();
    if (smsData.indexOf("STOP") >= 0 || smsData.indexOf("OFF") >= 0 || smsData.indexOf("BATAL") >= 0 || smsData.indexOf("SOS_STOP") >= 0)
    {
      if (sosActive)
      {
        sosActive = false;
        String smsStop = "✅ Mode SOS dimatikan via SMS!\n";
        if (gps.location.isValid()) {
          smsStop += "📍 Lokasi Terakhir:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
        }
        if (WiFi.status() == WL_CONNECTED) {
          sendTelegramMessage(smsStop);
        }
        sendSMSNotification(smsStop);
      }
      else
      {
        sendSMSNotification("ℹ️ Mode SOS saat ini sedang tidak aktif.");
      }
    }
    else if (smsData.indexOf("SOS") >= 0)
    {
      if (!sosActive)
      {
        sosActive = true;
        sosStartTime = millis();
        lastSosMessage = 0;

        String sosMsg = "🚨 MODE SOS DIAKTIFKAN VIA BALASAN SMS!\n";
        if (gps.location.isValid()) {
          sosMsg += "📍 Lokasi: " + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6) + "\n";
          sosMsg += "🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
        }
        if (WiFi.status() == WL_CONNECTED) {
          sendTelegramMessage(sosMsg);
          sendLocationToTelegram();
        }
        sendSMSNotification(sosMsg);
      }
    }
    else if (smsData.indexOf("LOKASI") >= 0 || smsData.indexOf("STATUS") >= 0)
    {
      String smsReply = "📊 Status GPS Tracker\n";
      if (gps.location.isValid()) {
        smsReply += "📍 Lat: " + String(gps.location.lat(), 6) + ", Lng: " + String(gps.location.lng(), 6) + "\n";
        smsReply += "🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      } else {
        smsReply += "📍 Status GPS: Menunggu Lock Satelit...";
      }
      sendSMSNotification(smsReply);
    }
  }
}

// ==========================================
// Implementasi Fungsi Linimasa & Geofencing
// ==========================================

void recordTimelinePoint()
{
  if (!gps.location.isValid() || !timelineActive) return;

  if (timelineCount > 0)
  {
    int lastIdx = (timelineCount - 1) % MAX_TIMELINE_POINTS;
    double dist = calculateDistance(timelineList[lastIdx].lat, timelineList[lastIdx].lng, gps.location.lat(), gps.location.lng());
    if (dist < 10.0 && (millis() - lastTimelineRecord < TIMELINE_INTERVAL))
    {
      return;
    }
  }

  int writeIdx = timelineCount % MAX_TIMELINE_POINTS;
  timelineList[writeIdx].lat = gps.location.lat();
  timelineList[writeIdx].lng = gps.location.lng();

  if (gps.time.isValid())
  {
    int wibHour = (gps.time.hour() + 7) % 24;
    timelineList[writeIdx].hour = wibHour;
    timelineList[writeIdx].minute = gps.time.minute();
    timelineList[writeIdx].second = gps.time.second();
    timelineList[writeIdx].validTime = true;
  }
  else
  {
    timelineList[writeIdx].validTime = false;
  }

  timelineCount++;
  lastTimelineRecord = millis();
  Serial.println("🗺️ [LINIMASA] Titik rute perjalanan baru dicatat!");
}

void sendTimelineToTelegram()
{
  if (timelineCount == 0)
  {
    sendTelegramMessage("ℹ️ Belum ada riwayat linimasa yang tercatat.");
    return;
  }

  int totalPoints = (timelineCount > MAX_TIMELINE_POINTS) ? MAX_TIMELINE_POINTS : timelineCount;
  int startIdx = (timelineCount > MAX_TIMELINE_POINTS) ? (timelineCount - MAX_TIMELINE_POINTS) : 0;

  String msg = "🗺️ LINIMASA (" + String(totalPoints) + " Titik Terakhir)\n";
  String googleMapsUrl = "https://www.google.com/maps/dir";

  for (int i = 0; i < totalPoints; i++)
  {
    int idx = (startIdx + i) % MAX_TIMELINE_POINTS;
    googleMapsUrl += "/" + String(timelineList[idx].lat, 6) + "," + String(timelineList[idx].lng, 6);
  }

  msg += "🔗 Peta Rute Lengkap:\n" + googleMapsUrl;
  sendTelegramMessage(msg);
}

String formatDistance(double meters)
{
  if (meters >= 1000.0)
  {
    return String(meters / 1000.0, 2) + " km";
  }
  else
  {
    return String(meters, 0) + " m";
  }
}

void displayGPSInfo()
{
  Serial.println("\n=== Status & Informasi GPS ===");
  if (gps.charsProcessed() < 10)
  {
    Serial.println("Status Wiring: ❌ Tidak ada data dari modul GPS.");
    return;
  }

  Serial.print("📡 Satelit Terdeteksi : ");
  if (gps.satellites.isValid()) {
    Serial.println(gps.satellites.value());
  } else {
    Serial.println("Mencari...");
  }

  if (gps.hdop.isValid()) {
    Serial.print("📶 Presisi (HDOP)    : ");
    Serial.println(gps.hdop.hdop());
  }

  if (gps.location.isValid())
  {
    Serial.print("📍 Lokasi            : ");
    Serial.print(gps.location.lat(), 6);
    Serial.print(", ");
    Serial.println(gps.location.lng(), 6);

    if (isHomeSet)
    {
      double distance = calculateDistance(HOME_LAT, HOME_LNG, gps.location.lat(), gps.location.lng());
      Serial.print("🏠 Jarak dari rumah  : ");
      Serial.println(formatDistance(distance));

      if (distance <= SAFE_ZONE_RADIUS) {
        Serial.println(" Status Zona         : ✅ Dalam Zona Aman");
      } else {
        Serial.println(" Status Zona         : ⚠️ KELUAR ZONA AMAN!");
      }
    }
    else
    {
      Serial.println("🏠 Koordinat Rumah   : ⏳ Belum di-set (Gunakan /setrumah)");
    }
  }
  else
  {
    Serial.println("📍 Status Lock       : ⏳ Menunggu GPS Fix / Lock...");
  }
  Serial.println("==============================\n");
}

void checkSafeZone()
{
  if (!gps.location.isValid() || !isHomeSet) return;

  double distance = calculateDistance(HOME_LAT, HOME_LNG, gps.location.lat(), gps.location.lng());

  if (distance > SAFE_ZONE_RADIUS)
  {
    if (!zoneAlertSent)
    {
      String alertMsg = "🚨 PERINGATAN! ANAK KELUAR ZONA AMAN!\n";
      alertMsg += "📍 Jarak: " + formatDistance(distance) + "\n";
      alertMsg += "⚠️ Radius Aman: " + formatDistance(SAFE_ZONE_RADIUS) + "\n";
      alertMsg += "🗺️ Peta Google Maps:\n";
      alertMsg += "https://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);

      // Kirim Notifikasi via Telegram (Jika ada WiFi)
      if (WiFi.status() == WL_CONNECTED) {
        sendTelegramMessage(alertMsg);
        sendLocationToTelegram();
      }

      // 📱 SELALU Kirim SMS Peringatan + Link Google Maps ke HP
      sendSMSNotification(alertMsg);

      zoneAlertSent = true;
      inSafeZone = false;
      lastZoneAlert = millis();
    }
    else if (millis() - lastZoneAlert >= ZONE_ALERT_INTERVAL)
    {
      String repeatAlertMsg = "🚨 PERINGATAN BERULANG! ANAK MASIH DI LUAR ZONA AMAN!\n";
      repeatAlertMsg += "📍 Jarak: " + formatDistance(distance) + "\n";
      repeatAlertMsg += "🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);

      if (WiFi.status() == WL_CONNECTED) {
        sendTelegramMessage(repeatAlertMsg);
      }
      sendSMSNotification(repeatAlertMsg);

      lastZoneAlert = millis();
    }
  }
  else if (distance <= SAFE_ZONE_RADIUS && !inSafeZone)
  {
    String safeMsg = "✅ ANAK KEMBALI KE ZONA AMAN!\n";
    safeMsg += "📍 Jarak dari rumah: " + formatDistance(distance) + "\n";
    safeMsg += "🏠 Dalam radius aman " + formatDistance(SAFE_ZONE_RADIUS);

    if (WiFi.status() == WL_CONNECTED) {
      sendTelegramMessage(safeMsg);
    }
    sendSMSNotification(safeMsg);

    zoneAlertSent = false;
    inSafeZone = true;
    lastZoneAlert = 0;
  }
}

double calculateDistance(double lat1, double lng1, double lat2, double lng2)
{
  const double R = 6371000.0;
  double lat1Rad = lat1 * PI / 180.0;
  double lat2Rad = lat2 * PI / 180.0;
  double deltaLat = (lat2 - lat1) * PI / 180.0;
  double deltaLng = (lng2 - lng1) * PI / 180.0;

  double a = sin(deltaLat / 2.0) * sin(deltaLat / 2.0) +
             cos(lat1Rad) * cos(lat2Rad) *
             sin(deltaLng / 2.0) * sin(deltaLng / 2.0);
  double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));

  return R * c;
}

// ==========================================
// Implementasi Telegram Bot (Khusus WiFi)
// ==========================================

void handleTelegramCommands()
{
  if (WiFi.status() == WL_CONNECTED)
  {
    String updates = getUpdates();
    if (updates != "")
    {
      processCommand(updates);
    }
  }
}

String getUpdates()
{
  String response = "";
  
  if (WiFi.status() == WL_CONNECTED)
  {
    HTTPClient http;
    String url = telegramApiUrl + "/getUpdates?limit=1&offset=" + String(lastUpdateId + 1);

    http.begin(url);
    int httpResponseCode = http.GET();

    if (httpResponseCode > 0)
    {
      response = http.getString();
    }
    http.end();
  }

  if (response != "")
  {
    DynamicJsonDocument doc(1024);
    DeserializationError error = deserializeJson(doc, response);

    if (!error && doc["ok"] == true && doc["result"][0]["message"]["text"])
    {
      String text = doc["result"][0]["message"]["text"].as<String>();
      String fromChatId = doc["result"][0]["message"]["chat"]["id"].as<String>();
      unsigned long updateId = doc["result"][0]["update_id"].as<unsigned long>();

      if (fromChatId == chatId && updateId > lastUpdateId)
      {
        lastUpdateId = updateId;
        return text;
      }
    }
  }

  return "";
}

void processCommand(String command)
{
  command.toLowerCase();

  if (command == "/lokasi" || command == "/location")
  {
    sendLocationToTelegram();
  }
  else if (command == "/linimasa" || command == "/rute" || command == "/timeline")
  {
    sendTimelineToTelegram();
  }
  else if (command == "/linimasa_on")
  {
    timelineActive = true;
    sendTelegramMessage("🟢 Fitur pencatatan Linimasa berhasil DIAKTIFKAN!");
  }
  else if (command == "/linimasa_off")
  {
    timelineActive = false;
    sendTelegramMessage("⏸️ Fitur pencatatan Linimasa telah DINONAKTIFKAN.");
  }
  else if (command == "/linimasa_reset")
  {
    timelineCount = 0;
    sendTelegramMessage("🗑️ Riwayat Linimasa berhasil DIBERSIHKAN.");
  }
  else if (command == "/setrumah" || command == "/sethome")
  {
    if (gps.location.isValid())
    {
      HOME_LAT = gps.location.lat();
      HOME_LNG = gps.location.lng();
      isHomeSet = true;

      String msg = "🏠 Koordinat Rumah Berhasil Diperbarui!\n";
      msg += "📍 Lat: " + String(HOME_LAT, 6) + "\n";
      msg += "📍 Lng: " + String(HOME_LNG, 6) + "\n";
      msg += "📏 Radius Aman: " + formatDistance(SAFE_ZONE_RADIUS);

      sendTelegramMessage(msg);
    }
    else
    {
      sendTelegramMessage("⚠️ GPS Belum Fix! Silakan tunggu sampai sinyal GPS terkunci.");
    }
  }
  else if (command.startsWith("/setradius"))
  {
    int spaceIndex = command.indexOf(' ');
    if (spaceIndex > 0)
    {
      String radiusStr = command.substring(spaceIndex + 1);
      double newRadius = radiusStr.toDouble();

      if (newRadius > 0 && newRadius <= 10000)
      {
        SAFE_ZONE_RADIUS = newRadius;
        String msg = "📏 Radius Zona Aman Diperbarui!\n";
        msg += "Radius Baru: " + formatDistance(SAFE_ZONE_RADIUS);
        sendTelegramMessage(msg);
      }
    }
  }
  else if (command == "/status")
  {
    String msg = "📊 Status Sistem & Zona Aman\n\n";
    msg += "📡 Satelit Terhubung: " + (gps.satellites.isValid() ? String(gps.satellites.value()) : "Mencari...") + "\n";
    msg += "🗺️ Status Linimasa   : " + String(timelineActive ? "🟢 Aktif" : "⏸️ Nonaktif") + "\n";
    msg += "🌐 Koneksi Aktif     : " + String(WiFi.status() == WL_CONNECTED ? "WiFi" : "Mode SMS SIM800L") + "\n";

    if (gps.location.isValid())
    {
      msg += "📍 Koordinat Saat Ini:\n";
      msg += "  Lat: " + String(gps.location.lat(), 6) + "\n";
      msg += "  Lng: " + String(gps.location.lng(), 6) + "\n";

      if (isHomeSet)
      {
        double distance = calculateDistance(HOME_LAT, HOME_LNG, gps.location.lat(), gps.location.lng());
        msg += "🏠 Jarak ke Rumah: " + formatDistance(distance) + "\n";
        msg += (distance <= SAFE_ZONE_RADIUS ? "✅ Status: DALAM ZONA AMAN" : "⚠️ Status: KELUAR ZONA AMAN!");
      }
    }

    sendTelegramMessage(msg);
  }
  else if (command == "/sos" || command == "/sos_on")
  {
    if (!sosActive)
    {
      sosActive = true;
      sosStartTime = millis();
      lastSosMessage = 0;

      String sosMsg = "🚨 MODE SOS DIAKTIFKAN VIA TELEGRAM!\n";
      if (gps.location.isValid()) {
        sosMsg += "📍 Lokasi: " + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6) + "\n";
        sosMsg += "🗺️ Peta:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      }
      sendTelegramMessage(sosMsg);
      sendLocationToTelegram();
      sendSMSNotification(sosMsg);
    }
  }
  else if (command == "/sos_stop" || command == "/sos_off")
  {
    if (sosActive)
    {
      sosActive = false;
      String sosEnd = "✅ Mode SOS berhasil dimatikan via Telegram!\n";
      if (gps.location.isValid()) {
        sosEnd += "📍 Lokasi Terakhir:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
      }
      sendTelegramMessage(sosEnd);
      sendSMSNotification(sosEnd);
    }
    else
    {
      sendTelegramMessage("ℹ️ Mode SOS sedang tidak aktif.");
    }
  }
  else if (command == "/help" || command == "/start")
  {
    String helpMsg = "📱 MENU BANTUAN TELEGRAM TRACKER\n\n";
    
    helpMsg += "📍 LOKASI & ROUTING:\n";
    helpMsg += "• /lokasi - Kirim posisi koordinat & peta lokasi terkini\n";
    helpMsg += "• /linimasa - Lihat rute perjalanan + Link Google Maps\n";
    helpMsg += "• /linimasa_on - Aktifkan pencatatan linimasa rute\n";
    helpMsg += "• /linimasa_off - Matikan pencatatan linimasa rute\n";
    helpMsg += "• /linimasa_reset - Bersihkan riwayat linimasa\n\n";

    helpMsg += "🏠 ZONA AMAN (GEOFENCING):\n";
    helpMsg += "• /setrumah - Set lokasi saat ini sebagai titik rumah\n";
    helpMsg += "• /setradius [meter] - Ubah radius aman (Contoh: /setradius 250)\n";
    helpMsg += "• /status - Cek status satelit, geofencing, koneksi & linimasa\n\n";

    helpMsg += "🚨 MODE DARURAT & SISTEM:\n";
    helpMsg += "• /sos_stop - Matikan peringatan mode SOS darurat\n";
    helpMsg += "• /help - Menampilkan menu bantuan ini\n\n";

    helpMsg += "💡 Catatan:\n";
    helpMsg += "• Tombol SOS fisik berada di GPIO 4 ESP32.\n";
    helpMsg += "• Notifikasi otomatis terkirim jika anak keluar zona aman.";

    sendTelegramMessage(helpMsg);
  }
}

void sendTelegramMessage(String message)
{
  if (WiFi.status() == WL_CONNECTED)
  {
    HTTPClient http;
    String url = telegramApiUrl + "/sendMessage";

    http.begin(url);
    http.addHeader("Content-Type", "application/json");

    String jsonPayload = "{\"chat_id\":\"" + chatId + "\",\"text\":\"" + message + "\"}";

    int httpResponseCode = http.POST(jsonPayload);
    if (httpResponseCode > 0)
    {
      Serial.println("Pesan Telegram terkirim via WiFi! Status: " + String(httpResponseCode));
    }
    http.end();
  }
  else
  {
    sendSMSNotification(message);
  }
}

void sendLocationToTelegram()
{
  if (!gps.location.isValid()) return;

  if (WiFi.status() == WL_CONNECTED)
  {
    HTTPClient http;
    String url = telegramApiUrl + "/sendLocation";

    http.begin(url);
    http.addHeader("Content-Type", "application/json");

    String jsonPayload = "{\"chat_id\":\"" + chatId + "\",\"latitude\":" + String(gps.location.lat(), 6) +
                         ",\"longitude\":" + String(gps.location.lng(), 6) + "}";

    int httpResponseCode = http.POST(jsonPayload);
    http.end();
  }
  else
  {
    String smsLocation = "📍 Lokasi GPS Terkini\n";
    smsLocation += "Lat: " + String(gps.location.lat(), 6) + ", Lng: " + String(gps.location.lng(), 6) + "\n";
    smsLocation += "🗺️ Peta Google Maps:\nhttps://www.google.com/maps?q=" + String(gps.location.lat(), 6) + "," + String(gps.location.lng(), 6);
    sendSMSNotification(smsLocation);
  }
}