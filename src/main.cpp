// Piano MIDI Recorder — ESP32 firmware
// Connects to a BLE MIDI piano, auto-records performances, uploads .mid to Dropbox

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <vector>
#include <esp_bt.h>

#include "config.h"

// ── Constants ──
const uint32_t SILENCE_MS = 30000; // Stop recording after 10s of silence

// BLE MIDI service & characteristic UUIDs (standard)
static BLEUUID MIDI_SVC("03B80E5A-EDE8-4B33-A751-6CE34EC4C700");
static BLEUUID MIDI_CHR("7772E5DB-3868-4112-A1A9-F2669D106BF3");

// ── State ──
struct MidiEvent { uint32_t t; uint8_t s, d1, d2; }; // timestamp, status, data1, data2
std::vector<MidiEvent> recording, pending;              // active & queued-for-upload buffers
bool isRec = false, hasPending = false, bleCon = false, doConnect = false;
uint32_t recStart = 0, lastNote = 0, lastUpload = 0, pendingNum = 0, fileCnt = 0;
bool bleSuspended = false;   // BLE paused during upload to free RAM for SSL
Preferences prefs;           // NVS storage for persistent file counter
BLEAdvertisedDevice* target = nullptr;
BLERemoteCharacteristic* midiChr = nullptr;
BLEClient* bleClient = nullptr;

// ── Dropbox OAuth2 ──
String currentAccessToken = "";
unsigned long tokenExpiresAt = 0;                       // millis() deadline
const unsigned long TOKEN_REFRESH_MARGIN_MS = 300000;    // Refresh 5 min before expiry

// Exchange refresh token for a new short-lived access token
bool refreshDropboxToken() {
    HTTPClient http;
    http.begin("https://api.dropbox.com/oauth2/token");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");

    String postData = String("refresh_token=") + REFRESH_TOKEN +
                      "&grant_type=refresh_token" +
                      String("&client_id=") + APP_KEY +
                      String("&client_secret=") + APP_SECRET;

    int httpCode = http.POST(postData);
    Serial.printf("refreshDropboxToken: httpCode=%d\n", httpCode);

    String payload = "";
    if (httpCode > 0) payload = http.getString();

    if (httpCode == 200) {
        DynamicJsonDocument doc(2048);
        auto err = deserializeJson(doc, payload);
        if (!err) {
            if (doc.containsKey("access_token")) {
                currentAccessToken = doc["access_token"].as<String>();
                unsigned long expiresIn = doc["expires_in"] | 14400UL; // Default 4h
                tokenExpiresAt = millis() + (expiresIn * 1000UL) - TOKEN_REFRESH_MARGIN_MS;
                Serial.printf("New access token obtained (expires in %lu sec)\n", expiresIn);
                http.end();
                return true;
            } else {
                Serial.println("No access_token in response");
                Serial.println(payload);
            }
        } else {
            Serial.print("JSON parse error: ");
            Serial.println(err.c_str());
            Serial.println(payload);
        }
    } else {
        Serial.printf("Refresh failed: %d\n", httpCode);
        if (payload.length()) Serial.println(payload);
    }
    http.end();
    return false;
}

// Return true if we have a valid token, refreshing proactively if needed
bool ensureValidToken() {
    if (currentAccessToken.length() > 0 && millis() < tokenExpiresAt) {
        return true;
    }
    Serial.println("Token expired or missing, refreshing...");
    currentAccessToken = "";
    tokenExpiresAt = 0;
    return refreshDropboxToken();
}

// Upload MIDI binary to Dropbox; retries once on 401 (token expired)
bool upload(std::vector<uint8_t>& data, uint32_t num) {
    char fn[20];
    snprintf(fn, sizeof(fn), "/%04lu.mid", num);
    char arg[64];
    snprintf(arg, sizeof(arg), "{\"path\":\"%s\",\"mode\":\"overwrite\"}", fn);

    for (int attempt = 0; attempt < 2; attempt++) {
        if (!ensureValidToken()) {
            Serial.println("Failed to obtain valid token");
            return false;
        }

        HTTPClient http;
        http.begin("https://content.dropboxapi.com/2/files/upload");
        http.addHeader("Authorization", String("Bearer ") + currentAccessToken);
        http.addHeader("Dropbox-API-Arg", arg);
        http.addHeader("Content-Type", "application/octet-stream");

        int httpCode = http.POST(data.data(), data.size());

        if (httpCode == 200) {
            Serial.printf("Upload success%s\n", attempt ? " (after refresh)" : "");
            http.end();
            return true;
        }

        String body = http.getString();
        Serial.printf("Upload failed (attempt %d): %d\n", attempt + 1, httpCode);
        if (body.length()) Serial.println(body);
        http.end();

        // Only retry on auth errors; invalidate token and loop
        if (httpCode == 401) {
            Serial.println("Token rejected, forcing refresh...");
            currentAccessToken = "";
            tokenExpiresAt = 0;
            continue;
        }
        break; // Non-auth error, don't retry
    }
    return false;
}

// ── MIDI File Generation ──

// Write MIDI variable-length quantity
void writeVL(std::vector<uint8_t>& b, uint32_t v) {
    uint8_t tmp[4]; int n = 0;
    tmp[n++] = v & 0x7F; v >>= 7;
    while (v) { tmp[n++] = (v & 0x7F) | 0x80; v >>= 7; }
    while (n--) b.push_back(tmp[n]);
}

// Build a complete Standard MIDI File (format 0, 480 ticks/beat) from recorded events
std::vector<uint8_t> makeMidi(std::vector<MidiEvent>& ev) {
    std::vector<uint8_t> f, trk;
    trk.insert(trk.end(), {0, 0xFF, 0x51, 3, 7, 0xA1, 0x20}); // Tempo: 120 BPM
    uint32_t last = 0;
    for (auto& e : ev) {
        uint32_t tk = e.t * 96 / 125;
        uint32_t ltk = last * 96 / 125;
        writeVL(trk, tk - ltk);
        trk.insert(trk.end(), {e.s, e.d1, e.d2});
        last = e.t;
    }
    trk.insert(trk.end(), {0, 0xFF, 0x2F, 0}); // End of track
    // MThd header: format 0, 1 track, 480 ticks/beat
    f.insert(f.end(), {'M','T','h','d', 0,0,0,6, 0,0, 0,1, 1,0xE0});
    f.insert(f.end(), {'M','T','r','k'}); // MTrk header + length
    f.insert(f.end(), {uint8_t(trk.size()>>24), uint8_t(trk.size()>>16), uint8_t(trk.size()>>8), uint8_t(trk.size())});
    f.insert(f.end(), trk.begin(), trk.end());
    return f;
}

// ── Recording Control ──

// Begin recording on first note
void startRec() { if (isRec) return; recording.clear(); recStart = lastNote = millis(); isRec = true; Serial.println("REC"); }

// End recording & queue for upload
void stopRec() {
    if (!isRec) return; isRec = false;
    Serial.printf("STOP %d events\n", recording.size());
    if (recording.size()) {
        pending = std::move(recording);        // Move to upload buffer
        fileCnt++; prefs.putUInt("n", fileCnt); // Persist counter to NVS
        pendingNum = fileCnt; hasPending = true; lastUpload = 0;
    }
}

// ── BLE MIDI Parsing ──

// Parse BLE-MIDI packet into note/pedal events
void parse(uint8_t* d, size_t len) {
    // BLE-MIDI: [header] [timestamp] [status] [data1] [data2] [timestamp] [status] ...
    // Minimum useful packet: 5 bytes (header + timestamp + 3-byte MIDI msg)
    if (len < 5) return;
    
    size_t i = 2;  // Skip header and first timestamp
    
    while (i < len) {
        uint8_t b = d[i];
        
        // Skip realtime messages (0xF8-0xFF including Active Sensing 0xFE)
        if (b >= 0xF8) { i++; continue; }
        
        // Skip timestamp bytes (bit 7 set, value typically 0x80-0xBF range in timestamps)
        // Timestamps have bit 7 set but are followed by a status byte
        // Status bytes for notes are 0x80-0x9F
        if ((b & 0x80) && (b & 0x40)) { i++; continue; }  // Timestamp has bits 7&6 set
        
        // Note Off (0x80-0x8F) or Note On (0x90-0x9F)
        if (b >= 0x80 && b <= 0x9F && i + 2 < len) {
            uint8_t st = b;
            uint8_t note = d[i+1] & 0x7F;
            uint8_t vel = d[i+2] & 0x7F;
            uint8_t type = st & 0xF0;
            
            // Validate: data bytes should have bit 7 clear
            if ((d[i+1] & 0x80) || (d[i+2] & 0x80)) { i++; continue; }
            
            MidiEvent e = {isRec ? millis() - recStart : 0, st, note, vel};
            if (type == 0x90 && vel == 0) e.s = 0x80 | (st & 0x0F); // Note-on vel=0 → note-off
            
            if (!isRec && type == 0x90 && vel > 0) { startRec(); e.t = 0; } // Auto-start
            if (isRec) { recording.push_back(e); lastNote = millis(); }
            
            Serial.printf("NOTE: %s %d vel=%d\n", (e.s & 0xF0) == 0x90 ? "ON" : "OFF", note, vel);
            i += 3;
        }
        // Control Change (0xB0-0xBF)
        else if (b >= 0xB0 && b <= 0xBF && i + 2 < len) {
            uint8_t cc = d[i+1] & 0x7F;
            uint8_t val = d[i+2] & 0x7F;
            
            if ((d[i+1] & 0x80) || (d[i+2] & 0x80)) { i++; continue; }
            
            if (cc == 64 && isRec) { // Sustain pedal only
                recording.push_back({millis() - recStart, b, cc, val});
                lastNote = millis();
                Serial.printf("PEDAL: %d\n", val);
            }
            i += 3;
        }
        else {
            i++;
        }
    }
}

// ── BLE Connection ──

// Called on each BLE MIDI notification
void notifyCB(BLERemoteCharacteristic*, uint8_t* d, size_t l, bool) { 
    if (l > 3) { // Skip Active Sensing (3-byte keepalive)
        Serial.printf("BLE[%d]: ", l);
        for (size_t i = 0; i < l; i++) Serial.printf("%02X ", d[i]);
        Serial.println();
    }
    parse(d, l); 
}

// Stop scanning once a MIDI device is found
class ScanCB : public BLEAdvertisedDeviceCallbacks {
    void onResult(BLEAdvertisedDevice dev) {
        if (dev.haveServiceUUID() && dev.isAdvertisingService(MIDI_SVC)) {
            BLEDevice::getScan()->stop();
            target = new BLEAdvertisedDevice(dev);
            doConnect = true;
        }
    }
};

// Connect to discovered BLE MIDI device and subscribe to notifications
bool connectBLE() {
    if (!target) return false;
    bleClient = BLEDevice::createClient();
    if (!bleClient->connect(target)) return false;
    auto svc = bleClient->getService(MIDI_SVC);
    if (!svc) { bleClient->disconnect(); return false; }
    midiChr = svc->getCharacteristic(MIDI_CHR);
    if (!midiChr) { bleClient->disconnect(); return false; }
    
    if (midiChr->canNotify()) {
        midiChr->registerForNotify(notifyCB);
        Serial.println("Notify registered");
    } else if (midiChr->canIndicate()) {
        midiChr->registerForNotify(notifyCB, false);
        Serial.println("Indicate registered");
    } else {
        Serial.println("No notify/indicate!");
    }
    
    bleCon = true; Serial.println("BLE OK - play to record");
    return true;
}

void scan() { BLEDevice::getScan()->setAdvertisedDeviceCallbacks(new ScanCB()); BLEDevice::getScan()->setActiveScan(true); BLEDevice::getScan()->start(10, false); }

// ── Setup & Main Loop ──

void setup() {
    Serial.begin(115200);
    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT); // Free classic BT memory
    prefs.begin("m", false); fileCnt = prefs.getUInt("n", 0); // Restore file counter
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    while (WiFi.status() != WL_CONNECTED) delay(500);
    Serial.printf("WiFi OK, next: %04lu.mid\n", fileCnt + 1);
    BLEDevice::init(""); scan(); // Start scanning for BLE MIDI devices
}

void loop() {
    if (doConnect) { connectBLE(); doConnect = false; }   // Connect when device found
    if (isRec && millis() - lastNote > SILENCE_MS) stopRec(); // Silence → stop

    // Upload pending recording (throttled to every 10s)
    if (hasPending && WiFi.status() == WL_CONNECTED && millis() - lastUpload > 10000) {
        lastUpload = millis();
        auto f = makeMidi(pending);

        // Suspend BLE to free RAM for HTTPS/SSL stack
        if (!bleSuspended) {
            if (bleClient && bleClient->isConnected()) bleClient->disconnect();
            BLEDevice::getScan()->stop();
            bleCon = false;
            doConnect = false;
            bleSuspended = true;
        }
        
        pending.clear();
        pending.shrink_to_fit();
        recording.shrink_to_fit();
        
        Serial.printf("Free heap: %d\n", ESP.getFreeHeap());
        
        if (upload(f, pendingNum)) { 
            hasPending = false; 
            Serial.println("UPLOADED"); 
            Serial.printf("File %04lu uploaded successfully\n", pendingNum);
        } else {
            Serial.println("Upload failed");
            Serial.printf("Failed to upload file %04lu\n", pendingNum);
            Serial.printf("Access token valid: %s\n", currentAccessToken.length() > 0 ? "yes" : "no");
            hasPending = false;  // Data lost, move on
        }

        // Resume BLE scanning after upload
        if (bleSuspended) {
            scan();
            bleSuspended = false;
        }
    }
    delay(10);
}