/*  UNO R4 WiFi  →  Red Pitaya (SCPI)
    - WiFiS3 (UNO R4 WiFi)
    - SCPI over TCP port 5000
    - LED chase via SCPI_RP library
    - Robust ASCII/VOLTS acquisition (waits for '}' block end)
*/

#include <WiFiS3.h>
#include "SCPI_RP.h"
#include "arduino_secrets.h"   // SECRET_SSID, SECRET_PASS

/************ User Config ************/
#define USE_STATIC_IP  1
IPAddress RP_IP(192, 168, 0, 17);   // Red Pitaya IP
const uint16_t RP_PORT = 5000;      // SCPI TCP port
// #define FORCE_TRIG_NOW  // uncomment to force capture even without a real signal

#if USE_STATIC_IP
IPAddress LOCAL_IP(192,168,0,50);
IPAddress GATEWAY (192,168,0,1);
IPAddress SUBNET  (255,255,255,0);
IPAddress DNS     (8,8,8,8);
#endif
/************************************/

WiFiClient client;
scpi_rp::SCPIRedPitaya rp;
bool rpReady = false;

/* ---------- TCP helpers ---------- */
void scpiFlush() {
  // Drain any pending bytes so next query starts clean
  while (client.available()) (void)client.read();
}

void scpiSend(const String& s) {
  if (!client.connected()) return;
  client.print(s);
  client.print("\r\n");   // SCPI best practice: CRLF
}

// Read a single "line" reply (until '\n'), trimming CR/LF.
String scpiQueryLine(const String& s, unsigned long timeoutMs = 2000) {
  if (!client.connected()) return "";
  scpiFlush();
  client.print(s);
  client.print("\r\n");

  String r;
  unsigned long t0 = millis();
  bool seenAny = false;
  while (millis() - t0 < timeoutMs) {
    while (client.available()) {
      char c = client.read();
      seenAny = true;
      if (c == '\n') {
        // strip trailing CR if present
        if (r.length() && r[r.length()-1] == '\r') r.remove(r.length()-1);
        return r;
      }
      r += c;
    }
  }
  // If timed out but we saw something, return it (even if partial)
  return r;
}

// Read an ASCII data block like "{v0,v1,...,vN}", ignoring newlines until '}'.
String scpiQueryAsciiBlock(const String& s, unsigned long timeoutMs = 5000) {
  if (!client.connected()) return "";
  scpiFlush();
  client.print(s);
  client.print("\r\n");

  String r;
  unsigned long t0 = millis();
  bool inBlock = false;
  while (millis() - t0 < timeoutMs) {
    while (client.available()) {
      char c = client.read();
      // Ignore leading blank lines
      if (!inBlock) {
        if (c == '{') { inBlock = true; r += c; }
        continue;
      }
      r += c;
      if (c == '}') return r; // complete block
    }
  }
  return r; // may be partial if timeout
}

bool connectWiFi(unsigned long timeoutMs = 30000) {
#if USE_STATIC_IP
  WiFi.config(LOCAL_IP, GATEWAY, SUBNET, DNS);
#endif
  WiFi.begin(SECRET_SSID, SECRET_PASS);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < timeoutMs) {
    delay(250);
  }
  // Some boards briefly show 0.0.0.0; wait a bit for a real IP
  if (WiFi.status() == WL_CONNECTED) {
    unsigned long t1 = millis();
    while (WiFi.localIP() == IPAddress(0,0,0,0) && millis() - t1 < 3000) {
      delay(50);
    }
  }
  return WiFi.status() == WL_CONNECTED;
}

bool connectRP() {
  if (client.connected()) return true;
  client.stop();
  if (!client.connect(RP_IP, RP_PORT)) return false;
  rp.initSocket(&client);     // bind SCPI library to this socket
  rpReady = true;
  return true;
}

/* ---------- LED helpers ---------- */
void setLED(uint8_t idx, bool on) {
  rp.dio.state((scpi_rp::EDIOPin)idx, on ? 1 : 0);
}
void ledChaseStep() {
  static uint8_t idx = 0;
  setLED(idx, true);
  delay(80);
  setLED(idx, false);
  idx = (idx + 1) & 0x07;
}

/* ---------- Acquisition ---------- */
// Acquire ~1024 samples from CH1 in ASCII/VOLTS and print a few to Serial.
bool acquireOnce_CH1_ASCII_Volts() {
  if (!client.connected()) return false;

  // Reset + setup (OS 2.x SCPI names)
  scpiSend("ACQ:RST");
  scpiSend("ACQ:DEC:Factor 128");       // decimation 1 → highest sample rate
  scpiSend("ACQ:SOUR1:GAIN LV");      // LV = ±1 V (use HV if needed on your model)
  scpiSend("ACQ:DATA:FORMAT VOLTS");  // data as volts
  scpiSend("ACQ:DATA:UNITS ASCII");   // ASCII (brace-delimited list)
  scpiSend("ACQ:TRIG:LEV 0");         // 0 V trigger
  scpiSend("ACQ:TRIG:DLY 0");         // trigger near middle of buffer

  scpiSend("ACQ:START");
  delay(1000);                        // warm up buffer a bit

  #ifdef FORCE_TRIG_NOW
    scpiSend("ACQ:TRIG NOW");
  #else
    scpiSend("ACQ:TRIG CH1_PE");      // trigger on CH1 positive edge
  #endif

  // Wait for post-trigger buffer fill (returns "1" when full)
  unsigned long t0 = millis();
  while (millis() - t0 < 3000) {
    String fill = scpiQueryLine("ACQ:TRIG:FILL?");
    if (fill.length() && fill[0] == '1') break;
    delay(10);
  }

  // Request 1024 oldest samples from CH1.
  // (You can also use ACQ:SOUR1:DATA? for the whole buffer.)
  String data = scpiQueryAsciiBlock("ACQ:SOUR1:DATA:OLD:N? 1024", 6000);

  int l = data.indexOf('{');
  int r = data.lastIndexOf('}');
  if (l < 0 || r <= l) {
    Serial.println("Parse error: no {...} block");
    Serial.println(data);  // show whatever we received for debugging
    return false;
  }

  String body = data.substring(l + 1, r);

  Serial.println(F("First 10 samples (V):"));
  int start = 0, count = 0;
  while (count < 10) {
    int comma = body.indexOf(',', start);
    String tok = (comma == -1) ? body.substring(start) : body.substring(start, comma);
    tok.trim();
    if (tok.length()) {
      Serial.println(tok.toFloat(), 6);
      count++;
    }
    if (comma == -1) break;
    start = comma + 1;
  }
  Serial.println(F("...acquire OK.\n"));
  return true;
}

/* ---------- Arduino ---------- */
void setup() {
  Serial.begin(115200);
  delay(150);

  Serial.print("WiFi connecting to ");
  Serial.println(SECRET_SSID);
  if (!connectWiFi()) {
    Serial.println("❌ WiFi failed");
    while (true) delay(1000);
  }
  Serial.print("✅ WiFi OK, IP = ");
  Serial.println(WiFi.localIP());

  Serial.print("Connecting to Red Pitaya ");
  Serial.print(RP_IP); Serial.print(":"); Serial.println(RP_PORT);
  if (!connectRP()) {
    Serial.println("❌ TCP connect failed (will retry in loop)");
  } else {
    Serial.println("✅ TCP connected");
  }

  // Clear LEDs
  for (uint8_t i = 0; i < 8; ++i) setLED(i, false);

  // One immediate acquisition at startup (optional)
  if (client.connected()) {
    acquireOnce_CH1_ASCII_Volts();
  }
}

void loop() {
  // Keep WiFi up
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    rpReady = false;   // force SCPI re-bind after reconnect
  }

  // Keep RP TCP up
  if (!client.connected()) {
    connectRP();
  }

  // LED heartbeat/chase
  if (client.connected() && rpReady) {
    ledChaseStep();
  } else {
    delay(200);
  }

  // Periodic acquisition every ~2 seconds
  static unsigned long tLast = 0;
  if (millis() - tLast > 2000 && client.connected()) {
    acquireOnce_CH1_ASCII_Volts();
    tLast = millis();
  }
}
