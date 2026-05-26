# Automatic Bluetooth MIDI Recorder

[![Build](https://github.com/ibidani/esp32-ble-midi-recorder/actions/workflows/build.yml/badge.svg)](https://github.com/ibidani/esp32-ble-midi-recorder/actions/workflows/build.yml)
[![Stars](https://img.shields.io/github/stars/ibidani/esp32-ble-midi-recorder)](https://github.com/ibidani/esp32-ble-midi-recorder/stargazers)
[![Forks](https://img.shields.io/github/forks/ibidani/esp32-ble-midi-recorder)](https://github.com/ibidani/esp32-ble-midi-recorder/forks)
[![Latest Release](https://img.shields.io/github/v/release/ibidani/esp32-ble-midi-recorder)](https://github.com/ibidani/esp32-ble-midi-recorder/releases)
[![Downloads](https://img.shields.io/github/downloads/ibidani/esp32-ble-midi-recorder/total)](https://github.com/ibidani/esp32-ble-midi-recorder/releases)
[![Last Commit](https://img.shields.io/github/last-commit/ibidani/esp32-ble-midi-recorder)](https://github.com/ibidani/esp32-ble-midi-recorder/commits/main)
[![License](https://img.shields.io/github/license/ibidani/esp32-ble-midi-recorder)](LICENSE)
[![Views](https://visitor-badge.laobi.icu/badge?page_id=ibidani.esp32-ble-midi-recorder)](https://github.com/ibidani/esp32-ble-midi-recorder)

An ESP32-based device that automatically records everything you play on any Bluetooth MIDI instrument and uploads it to Dropbox as standard MIDI files. Never lose a musical idea again.

Works with **digital pianos**, **guitars** (via BLE MIDI adapters like Fishman TriplePlay, Jamstik, or WIDI), **wind controllers**, **electronic drum kits**, and any other instrument that transmits BLE MIDI.

## Architecture

```mermaid
flowchart LR
    subgraph Piano["🎵 BLE MIDI Instrument"]
        BLE_TX["BLE MIDI\nTransmitter"]
    end

    subgraph ESP["⚡ ESP32 (~$5)"]
        direction TB
        BLE_RX["📡 BLE MIDI\nReceiver"]
        REC["🎵 Auto Recorder\nStart on Note\nStop on Silence"]
        MIDI["📄 MIDI File\nGenerator"]
        WIFI["📶 WiFi\nUploader"]
        BLE_RX --> REC --> MIDI --> WIFI
    end

    subgraph Cloud["☁️ Dropbox"]
        FILES["📁 MIDI Files\n0001.mid\n0002.mid\n0003.mid\n..."]
    end

    BLE_TX -- "Bluetooth Low Energy" --> BLE_RX
    WIFI -- "HTTPS + OAuth2\nRefresh Token" --> FILES

    style Piano fill:#1a1a2e,stroke:#e94560,color:#fff,stroke-width:2px
    style ESP fill:#16213e,stroke:#0f3460,color:#fff,stroke-width:2px
    style Cloud fill:#0f3460,stroke:#53a8b6,color:#fff,stroke-width:2px
    style BLE_TX fill:#e94560,stroke:#e94560,color:#fff
    style BLE_RX fill:#533483,stroke:#533483,color:#fff
    style REC fill:#e94560,stroke:#e94560,color:#fff
    style MIDI fill:#2b2d42,stroke:#8d99ae,color:#fff
    style WIFI fill:#0f3460,stroke:#53a8b6,color:#fff
    style FILES fill:#53a8b6,stroke:#53a8b6,color:#1a1a2e
```

## How It Works

1. **ESP32 connects to your instrument** via Bluetooth Low Energy (BLE MIDI)
2. **Starts recording automatically** when you play the first note
3. **Stops after 10 seconds of silence** and generates a standard `.mid` file
4. **Uploads to Dropbox** over WiFi — your recordings are waiting in the cloud

No buttons. No laptop. No app. Just pick up your instrument and play.

### Recording & Upload Lifecycle

```mermaid
sequenceDiagram
    participant 🎹 as 🎹 Piano
    participant 📡 as 📡 ESP32
    participant ☁️ as ☁️ Dropbox

    Note over 📡: Power on → WiFi connect → BLE scan
    🎹->>📡: BLE MIDI pairing
    Note over 📡: Waiting for notes...

    rect rgb(233, 69, 96, 0.1)
        Note over 🎹,📡: Recording Session
        🎹->>📡: 🎵 Note On (C4, vel=80)
        Note over 📡: Auto-start recording
        🎹->>📡: 🎵 Note On / Off / Pedal events
        🎹->>📡: 🎵 ...more notes...
        Note over 📡: 10s silence detected
        Note over 📡: Stop recording
    end

    rect rgb(83, 168, 182, 0.1)
        Note over 📡,☁️: Upload
        📡->>📡: Generate MIDI file
        📡->>📡: Disconnect BLE (free RAM)
        📡->>☁️: POST /oauth2/token (refresh)
        ☁️-->>📡: New access token
        📡->>☁️: POST /files/upload (0001.mid)
        ☁️-->>📡: 200 OK ✅
        📡->>📡: Reconnect BLE
    end

    Note over 📡: Ready for next session...
```

## Features

- **Automatic recording** — starts on first note, stops on silence
- **BLE MIDI** — wireless connection to any Bluetooth MIDI instrument
- **Standard MIDI files** — compatible with any DAW, notation software, or MIDI player
- **Cloud upload** — auto-uploads to Dropbox with OAuth2 refresh token flow
- **Sustain pedal** — captures pedal (CC64) events
- **Note velocity** — every nuance is recorded
- **Persistent file counter** — survives reboots, never overwrites previous recordings
- **Tiny footprint** — runs on a $5 ESP32 with ~18% RAM / ~54% flash usage

## Hardware

- **ESP32 dev board** (any variant with BLE support)
- **USB cable** for power
- Any **Bluetooth MIDI instrument**, for example:
  - **Digital piano / keyboard** — Yamaha, Roland, Kawai, Casio with built-in BLE MIDI
  - **Guitar** — Fishman TriplePlay, Jamstik, or any guitar + BLE MIDI adapter (e.g. CME WIDI)
  - **Wind controller** — Artinoise re.corder, Robkoo R1, or similar
  - **Electronic drums** — any kit with a BLE MIDI-capable module
  - Any instrument with a standard MIDI output + a BLE MIDI adapter (e.g. WIDI Master)

## Setup

### 1. Clone & Configure

```bash
git clone https://github.com/ibidani/esp32-ble-midi-recorder.git
cd piano-midi-recorder
cp src/config.h.example src/config.h
```

Edit `src/config.h` with your credentials:

```cpp
const char* WIFI_SSID = "your-wifi-ssid";
const char* WIFI_PASSWORD = "your-wifi-password";

const char* APP_KEY = "your-dropbox-app-key";
const char* APP_SECRET = "your-dropbox-app-secret";
const char* REFRESH_TOKEN = "your-dropbox-refresh-token";
```

### 2. Get Dropbox Credentials

1. Create an app at [Dropbox App Console](https://www.dropbox.com/developers/apps)
   - Choose **Scoped access** → **Full Dropbox** (or App folder)
   - Under Permissions, enable `files.content.write` and `files.content.read`

2. Get an authorization code — open this URL in your browser:

   ```
   https://www.dropbox.com/oauth2/authorize?client_id=YOUR_APP_KEY&token_access_type=offline&response_type=code&redirect_uri=http://localhost
   ```

   Authorize the app, then copy the `code` parameter from the redirect URL.

3. Exchange the code for a refresh token:

   ```bash
   curl -X POST https://api.dropbox.com/oauth2/token \
     -d code=YOUR_AUTH_CODE \
     -d grant_type=authorization_code \
     -d client_id=YOUR_APP_KEY \
     -d client_secret=YOUR_APP_SECRET \
     -d redirect_uri=http://localhost
   ```

   Copy the `refresh_token` from the JSON response into your `config.h`.

### 3. Build & Flash

Requires [PlatformIO](https://platformio.org/).

```bash
pio run -t upload
```

Monitor serial output:

```bash
pio device monitor
```

#### Alternative: Flash a pre-built binary

If you don't want to install PlatformIO, download the latest `piano-midi-recorder-vX.Y.Z.bin` from the [Releases page](https://github.com/ibidani/esp32-ble-midi-recorder/releases) and flash with [esptool](https://github.com/espressif/esptool):

```bash
pip install esptool
esptool.py --chip esp32 --port /dev/ttyUSB0 write_flash 0x10000 piano-midi-recorder-vX.Y.Z.bin
```

> **Note:** Pre-built binaries contain placeholder credentials and won't connect to WiFi or Dropbox. You must build from source with your own `config.h`.

## Usage

1. Power on the ESP32 — it connects to WiFi, then scans for BLE MIDI devices
2. Turn on your instrument's Bluetooth (or BLE MIDI adapter) — the ESP32 connects automatically
3. **Play!** Recording starts on the first note
4. Stop playing — after 10s of silence, recording stops and uploads to Dropbox
5. Find your `.mid` files in your Dropbox root (named `0001.mid`, `0002.mid`, ...)

## Project Structure

```
src/
  main.cpp          - Main firmware (BLE, recording, MIDI, upload)
  config.h          - Your credentials (git-ignored)
  config.h.example  - Template for config.h
platformio.ini      - PlatformIO build configuration
```

## License

MIT
