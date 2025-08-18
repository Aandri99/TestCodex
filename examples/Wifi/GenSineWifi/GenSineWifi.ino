/*  UNO R4 WiFi  →  Red Pitaya (SCPI) : Slow Analog I/Os
    - Set AOUT0..AOUT3 with volts (0..1.8 V)
    - Read AIN0..AIN3 in volts (0..3.3 V)
    - WiFiS3 networking (UNO R4 WiFi)
    - SCPI TCP port 5000 on Red Pitaya
*/

#include <WiFiS3.h>
#include "arduino_secrets.h"   // SECRET_SSID, SECRET_PASS

/************ User Config ************/
#define USE_STATIC_IP  1
IPAddress RP_IP(192, 168, 0, 17);  // Red Pitaya IP
const uint16_t RP_PORT = 5000;     // SCPI server port

#if USE_STATIC_IP
IPAddress LOCAL_IP(192,168,0,50);
IPAddress GATEWAY (192,168,0,1);
IPAddress SUBNET  (255,255,255,0);
IPAddress DNS     (8,8,8,8);
#endif
/************************************/

WiFiClient client;

/* ---------- TCP helpers ---------- */
void scpiFlush() { while (client.available()) (void)client.read(); }

void scpiSend(const String& s) {
  if (!client.connected()) return;
  client.print(s);
  client.print("\r\n");        // CRLF is safest with RP SCPI
}

String scpiQueryLine(const String& s, unsigned long timeoutMs = 2000) {
  if (!client.connected()) return "";
  scpiFlush();
  client.print(s);
  client.print("\r\n");
  String r;
  unsigned long t0 = millis();
  while (millis() - t0 < timeoutMs) {
    while (client.available()) {
      char c = client.read();
      if (c == '\n') {
        if (r.endsWith("\r")) r.remove(r.length()-1);
        return r;
      }
      r += c;
    }
  }
  return r; // partial on timeout
}

/* ---------- WiFi / RP connect ---------- */
bool connectWiFi(unsigned long timeoutMs = 30000) {
#if USE_STATIC_IP
  WiFi.config(LOCAL_IP, GATEWAY, SUBNET, DNS);
#endif
  WiFi.begin(SECRET_SSID, SECRET_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < timeoutMs) delay(250);
  if (WiFi.status() != WL_CONNECTED) return false;

  // Ensure we got a real IP (not 0.0.0.0)
  unsigned long t1 = millis();
  while (WiFi.localIP() == IPAddress(0,0,0,0) && (millis() - t1) < 3000) delay(50);
  return true;
}

bool connectRP() {
  if (client.connected()) return true;
  client.stop();
  return client.connect(RP_IP, RP_PORT);
}

/* ---------- Slow Analog helpers ---------- */
// Clamp helper
static inline float clampf(float x, float lo, float hi) {
  if (x < lo) return lo;
  if (x > hi) return hi;
  return x;
}

// Set AOUT[n] (n=0..3) in Volts, range 0..1.8 V
bool setAout(uint8_t n, float volts) {
  if (n > 3) return false;
  volts = clampf(volts, 0.0f, 1.8f);   // AOUT range
  String cmd = String("ANALOG:PIN AOUT") + n + "," + String(volts, 6);
  scpiSend(cmd);
  return true;
}

// Read AIN[n] (n=0..3) in Volts (0..3.3 V). Returns true on success.
bool readAin(uint8_t n, float &volts_out) {
  if (n > 3) return false;
  String resp = scpiQueryLine(String("ANALOG:PIN? AIN") + n, 2000);
  if (resp.length() == 0) return false;
  volts_out = resp.toFloat();
  return true;
}

// Optional: read back AOUT[n] (what DAC is currently set to)
bool readAout(uint8_t n, float &volts_out) {
  if (n > 3) return false;
  String resp = scpiQueryLine(String("ANALOG:PIN? AOUT") + n, 2000);
  if (resp.length() == 0) return false;
  volts_out = resp.toFloat();
  return true;
}

/* ---------- Demo ---------- */
void setup() {
  Serial.begin(115200);
  delay(150);

  Serial.print("WiFi connecting to "); Serial.println(SECRET_SSID);
  if (!connectWiFi()) { Serial.println("❌ WiFi failed"); while (true) delay(1000); }
  Serial.print("✅ WiFi OK, IP = "); Serial.println(WiFi.localIP());

  Serial.print("Connecting to Red Pitaya "); Serial.print(RP_IP); Serial.print(":"); Serial.println(RP_PORT);
  if (!connectRP()) { Serial.println("❌ TCP connect failed"); while (true) delay(1000); }
  Serial.println("✅ TCP connected");

  // Reset slow analogs to 0 V
  scpiSend("ANALOG:RST");    // sets all AOUTx = 0 V
  delay(50);

  // Example: set AOUT0 = 0.50 V, AOUT1 = 1.20 V
  setAout(0, 0.50f);
  setAout(1, 1.20f);

  float v0=0, v1=0;
  readAout(0, v0);
  readAout(1, v1);
  Serial.print("AOUT0="); Serial.print(v0,3); Serial.print(" V,  AOUT1="); Serial.print(v1,3); Serial.println(" V");
  Serial.println("Connect AOUT0 → AIN0 (BNC/headers) to see it on AIN0.");
}

void loop() {
  // Reconnect logic
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  if (!client.connected()) connectRP();

  // Sweep AOUT0 from 0.0 V to 1.8 V and read back AIN0..AIN3
  static float v = 0.0f;
  setAout(0, v);

  float ain[4] = {0,0,0,0};
  for (uint8_t i=0;i<4;i++) {
    float val;
    if (readAin(i, val)) ain[i] = val;
  }

  Serial.print("Set AOUT0="); Serial.print(v,3); Serial.print(" V  |  ");
  Serial.print("AIN0="); Serial.print(ain[0],3); Serial.print(" V  ");
  Serial.print("AIN1="); Serial.print(ain[1],3); Serial.print(" V  ");
  Serial.print("AIN2="); Serial.print(ain[2],3); Serial.print(" V  ");
  Serial.print("AIN3="); Serial.print(ain[3],3); Serial.println(" V");

  v += 0.05f;
  if (v > 1.8f) v = 0.0f;   // wrap at AOUT max

  delay(300);
}
