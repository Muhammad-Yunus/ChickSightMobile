<div align="center">

# 🐤 ChickSight Mobile

**Real-time Chute (*Prosotan*) DOC Counter & Hatchery Telemetry Android App**

*Automated day-old chick counting as chicks slide down a hatchery chute from an edge AI camera — built natively with Kotlin, Jetpack Compose, Material 3, and dual Node-RED / on-device persistence.*

<p>
  <img src="https://img.shields.io/badge/Kotlin-2.4-7F52FF?style=for-the-badge&logo=kotlin&logoColor=fff" alt="Kotlin" />
  <img src="https://img.shields.io/badge/Jetpack_Compose-Material_3-4285F4?style=for-the-badge&logo=jetpackcompose&logoColor=fff" alt="Jetpack Compose Material 3" />
  <img src="https://img.shields.io/badge/Android-SDK_24--36-3DDC84?style=for-the-badge&logo=android&logoColor=000" alt="Android SDK 24-36" />
  <img src="https://img.shields.io/badge/OkHttp_4-WebSocket_%26_MJPEG-0F172A?style=for-the-badge" alt="OkHttp WebSocket and MJPEG" />
  <img src="https://img.shields.io/badge/Node--RED-Backend_Compatible-8F0000?style=for-the-badge&logo=nodered&logoColor=fff" alt="Node-RED Compatible" />
  <img src="https://img.shields.io/badge/Gemini_2.5-AI_Inspector-facc15?style=for-the-badge&logo=googlegemini&logoColor=000" alt="Gemini 2.5 AI Inspector" />
</p>

</div>

---

## Overview

**ChickSight Mobile** is the native Android conversion of [ChickSight](https://github.com/Muhammad-Yunus/ChickSight). It monitors and counts Day-Old Chicks (DOC) sliding down hatchery chutes (*prosotan*) into grading or packing stations.

The app pairs directly with an edge AI camera facing the chute (over WebSocket port `8090` or MJPEG port `8080`), renders a configurable **counting line** (`horizontal` or `vertical`, `10%–90%`, 4 slide directions) directly over the live video viewport, runs an on-device **Multi-Object Tracker** (`ChuteObjectTracker`) to accumulate line-crossing `trackId` events per session without double-counting, triggers capacity/congestion alerts, exports detection logs as CSV via Android's share sheet, and provides an **AI Inspector DOC** chat bottom sheet.

ChickSight Mobile runs with **interchangeable backend options**:
- **Local On-Device Mode** — Zero external server required; stores operator accounts (salted SHA-256), active sessions, camera calibration, 7-day trends, snapshots, and alerts directly in on-device storage (`LocalStoreEngine`).
- **Node-RED Sync Mode (`:1880`)** — Auto-discovers or manually connects to a Node-RED backend (`flows.json`), syncing REST endpoints (`/api/...`), `/ws/live` broadcasts, and Gemini 2.5 Flash AI analysis (`/api/ai/analyze`).
- **Pure-C SG2002 Backend (`backend-c/`, `:1880` & `:8090`)** — Drop-in C11 + POSIX pthreads replacement built for Sophgo SG2002 (e.g. Seeed reCamera) with decoupled VPSS capture, TPU `.cvimodel` inference via TDL SDK, and HTTP/WS API parity with Node-RED.

---

## Project Structure

```text
ChickSight Mobile/
├── app/
│   ├── build.gradle.kts                                   # App Gradle config, Compose BOM, OkHttp, Secrets plugin
│   └── src/
│       └── main/
│           ├── AndroidManifest.xml                        # INTERNET, ACCESS_NETWORK_STATE, cleartext local LAN traffic
│           ├── java/com/example/
│           │   ├── MainActivity.kt                        # Edge-to-edge host, ChickSightTheme & ChickSightApp entry
│           │   ├── data/
│           │   │   ├── AiRepository.kt                    # Node-RED Gemini relay + labeled local telemetry placeholder
│           │   │   ├── CameraStreamManager.kt             # Port-8090 WebSocket, MJPEG multipart parser & IP auto-probe
│           │   │   ├── LocalStoreEngine.kt                # On-device salted SHA-256 auth, sessions, trends & CSV store
│           │   │   └── NodeRedApiClient.kt                # Node-RED (:1880) REST API, health scan & /ws/live client
│           │   ├── model/
│           │   │   └── ChickSightModels.kt                # Domain models, enums & wire serialization helpers
│           │   ├── tracker/
│           │   │   ├── ChuteObjectTracker.kt              # IoU centroid tracker, hysteresis & segment-crossing counter
│           │   │   └── YoloParser.kt                      # Port-8090 JSON/YOLO payload & normalized box parser
│           │   ├── ui/
│           │   │   ├── AiAssistantSheet.kt                # AI Inspector DOC ModalBottomSheet with quick prompts & frame toggle
│           │   │   ├── AuthScreen.kt                      # Operator login/register + Node-RED server scanner/connector
│           │   │   ├── ChickSightApp.kt                   # Adaptive NavigationBar/NavigationRail, Bento dashboard & dialogs
│           │   │   ├── DashboardCharts.kt                 # Bento metric cards, 7-day bar chart, throughput & confidence charts
│           │   │   ├── LiveCameraHero.kt                  # Fit-aligned live video, Canvas counting line, boxes & arc gauge
│           │   │   ├── SecondaryViews.kt                  # Camera radar pairing, touch line calibration, batches, thresholds & logs
│           │   │   └── theme/
│           │   │       ├── Color.kt                       # Warm stone (#F4F5F0), dark slate (#0D0F12) & canary (#FACC15) tokens
│           │   │       ├── Theme.kt                       # Material 3 Light/Dark ColorSchemes & rounded Bento Shapes
│           │   │       └── Type.kt                        # Plus Jakarta Sans & JetBrains Mono typography scale
│           │   └── viewmodel/
│           │       └── ChickSightViewModel.kt             # StateFlow state holder, auto-sync, camera & AI orchestration
│           └── res/
│               ├── drawable/                              # Adaptive launcher foreground/background assets
│               ├── font/                                  # Bundled Plus Jakarta Sans & JetBrains Mono (.ttf)
│               ├── mipmap-*/                              # Custom adaptive & round launcher icons (mdpi–xxxhdpi)
│               └── values/strings.xml                     # App display name ("ChickSight Mobile")
├── backend-c/                                             # Optional Pure-C SG2002 TDL+VPSS drop-in backend (:1880 & :8090)
├── gradle/libs.versions.toml                              # Centralized AndroidX, Compose, OkHttp & Kotlin versions
├── metadata.json                                          # Platform identity metadata ("ChickSight Mobile")
├── README.md                                              # Project documentation
└── settings.gradle.kts                                    # Root project configuration
```

---

## System Architecture

```text
+-----------------------------------+        ws://<cam-ip>:8090 / MJPEG :8080
|   Edge AI Camera (e.g. reCamera)  | -----------------------------------------+
|  - Base64 JPEG / MJPEG Stream     |                                          |
|  - YOLO Boxes, Scores, Perf (ms)  |                                          v
+-----------------------------------+                         +-----------------------------------+
                                                              |        ChickSight Mobile          |
                                                              |      (Kotlin + Jetpack Compose)   |
+-----------------------------------+   HTTP/WS (:1880)       |                                   |
|  Node-RED OR Pure-C SG2002 Backend| <---------------------> |  - CameraStreamManager + YoloParser|
|  - /api/auth/*, /api/dashboard    |                         |  - ChuteObjectTracker (IoU + Line)|
|  - /api/batches, /api/snapshots   |                         |  - Bento Dashboard & Calibration  |
|  - /api/ai/analyze, TPU .cvimodel |                         |  - LocalStoreEngine (Offline DB)  |
+-----------------------------------+                         +-----------------------------------+
```

### How Data Flows

1. **Edge Camera (`ws://<camera-ip>:8090` & `http://<camera-ip>:8080`)**
   - Faces the DOC chute (*prosotan*) and streams real-time base64 JPEG frames (or MJPEG multipart frames on `:8080`), frame dimensions `resolution: [w, h]`, bounding boxes `[cx, cy, w, h, score, classIdx]`, tracking IDs (`data.tracks`), and inference timing (`perf`).
   - Connects **directly from the Android device** via OkHttp WebSocket (`CameraStreamManager`) — supporting both camera AP hotspot (`192.168.42.1:8090`) and active Wi-Fi LAN subnet scanning without routing heavy video frames through a middle server.

2. **On-Device Tracker & Calibration (`YoloParser` + `ChuteObjectTracker`)**
   - Parses multiple YOLO/reCamera JSON coordinate conventions (`center` vs `topleft`, pixel vs normalized `0..1`) and filters detections by the user's confidence threshold.
   - Associates tracks frame-to-frame via spatial/IoU matching, applies directional normal hysteresis + line-segment intersection deduplication so each chick crossing the configured counting line increments the active session total accurately once.
   - `LiveCameraHero` & `CameraCalibrationView` render the counting line, active counting zone, directional arrow, and bounding boxes with aspect-ratio-matched (`ContentScale.Fit`) Canvas coordinates and touch-drag line calibration (`10%–90%`).

3. **Dual Persistence (`LocalStoreEngine` & `NodeRedApiClient`)**
   - **Local Mode**: Stores users (salted SHA-256 hashes), session tokens, camera configurations, DOC batches, detection snapshots, 7-day trend aggregations, and alerts in `filesDir/chicksight_local_store.json`.
   - **Node-RED Mode**: Connects to an existing ChickSight Node-RED server on port `1880` (via automatic subnet scan or manual URL entry), authenticating via Bearer tokens and subscribing to `/ws/live` for real-time alerts and synced detections.

4. **AI Inspector DOC (`AiAssistantSheet` + `AiRepository`)**
   - **Node-RED Connected**: Sends the operator's question, live chute telemetry (`totalCount`, `inZoneCount`, `avgConfidence`, `fps`), and optional current camera JPEG frame to `POST /api/ai/analyze` on Node-RED (powered by Gemini 2.5 Flash).
   - **Local Mode**: Displays a clearly labeled telemetry sample response when Firebase AI Logic is not provisioned, summarizing live chute counts, active session progress, FPS, and average detection confidence.

---

## Tech Stack

| Layer | Technology | Role |
| :--- | :--- | :--- |
| **Language & UI** | Kotlin + Jetpack Compose (Material 3) | Adaptive Bento dashboard (`NavigationBar` / `NavigationRail`), Canvas overlays, dark/light themes |
| **State & Concurrency** | `AndroidViewModel` + `StateFlow` + Coroutines | Lifecycle-safe reactive UI state, background scanning, auto-sync throttling |
| **Networking & Streams** | OkHttp 4 (`WebSocket`, `HttpURLConnection` MJPEG) | Direct `:8090` camera stream, `:8080` MJPEG boundary decoder, `:1880` Node-RED REST & `/ws/live` |
| **Computer Vision Logic** | `YoloParser` + `ChuteObjectTracker` | Box normalization, coordinate conversion, IoU tracking & line-crossing deduplication |
| **Typography & Theme** | Plus Jakarta Sans + JetBrains Mono | Local bundled `.ttf` typography with warm stone (`#F4F5F0`), dark slate (`#0D0F12`), and canary yellow (`#FACC15`) |
| **Local Persistence** | `LocalStoreEngine` + `SharedPreferences` | Offline-first auth, session history, alerts, snapshots & CSV export via Android `Intent.ACTION_SEND` |
| **Optional Backend / AI** | Node-RED (`flows.json`) + Gemini 2.5 Flash | Multi-device sync & server-side Gemini multimodal chute analysis |

---

## Key Features

- **Live Chute Hero & Target Progress Gauge**: Real-time camera feed (WebSocket Base64 or MJPEG fallback) with precision `ContentScale.Fit` counting line, directional arrow, bounding boxes, top icon-only camera & session counter reset buttons, and a bottom-aligned collapsible target progress pill that stays clear of the on-screen counter badge.
- **Interactive Camera Pairing & Line Calibration**: One-tap radar scan for `:8090` cameras on AP/LAN, manual WebSocket/MJPEG entry, plus touch-draggable horizontal/vertical counting line and 4-way flow direction controls.
- **Bento Telemetry & Charts**: 2x2 quick metric cards (*Di Prosotan*, *Total Sesi*, *Total Hari Ini*, *Sisa Target*), 7-day trend bar chart, 14-slot detection volume chart, inference latency/FPS/accuracy grouped bars, and confidence timeline area chart.
- **DOC Sessions (*Sesi DOC*) & Thresholds**: Consistent rounded Bento buttons and inputs to create, complete, reactivate, and delete hatchery batches; tune YOLO confidence sensitivity (`15%–95%`) and target container capacity (`1–2000` chicks).
- **Detection Logs & CSV Export**: Searchable snapshot history with Android system Share Sheet CSV export (`text/csv`, zero storage permissions required).
- **AI Inspector DOC**: Bottom sheet assistant with Indonesian quick prompts, live frame attachment toggle, and clear chat history.

---

## How to Build

### Prerequisites

- **Android Studio** Ladybug / Narwhal or newer (with **JDK 11+**)
- **Android SDK** (`compileSdk 36`, `minSdk 24`, `targetSdk 36`)
- *(Optional)* **Node-RED** `>= 3.x` running the ChickSight flow on port `1880`
- *(Optional)* An edge AI camera (e.g., Seeed reCamera) streaming detections on port `8090`

### 1. Build Debug APK

```bash
./gradlew assembleDebug
```

The APK will be generated at `app/build/outputs/apk/debug/app-debug.apk`.

### 2. Run Unit & Robolectric Tests

```bash
./gradlew :app:testDebugUnitTest
```

---

## Camera & Node-RED Setup Guide

1. **Direct Edge Camera Mode (No Server Needed)**
   - Connect your Android device to your camera's Wi-Fi hotspot (`192.168.42.1`) or the same local Wi-Fi network.
   - Sign in on the **Auth** screen (local mode works immediately).
   - Open the **Kamera** tab → tap **Pindai Ulang** (or expand *Pengaturan Alamat Manual* to enter `ws://<camera-ip>:8090` and optional `http://<camera-ip>:8080/?action=stream`).
   - Adjust the **Garis Hitung & Arah Prosotan** directly by dragging on the preview canvas and tap **Simpan Garis & Arah**.
   - On reCamera `model` nodes, leave **Assign ID to Object**, **Count Object**, and **Draw line for section** unchecked so edge YOLO runs at maximum FPS while **ChickSight Mobile** handles tracking and counting locally.

2. **Node-RED or Pure-C SG2002 Backend (`:1880`)**
   - Deploy `nodered/flows.json` from the [ChickSight repository](https://github.com/Muhammad-Yunus/ChickSight) on Node-RED, **or** build and run the drop-in C backend in [`backend-c/`](backend-c/README.md) directly on Sophgo SG2002 (with optional `GEMINI_API_KEY` set in its environment for Gemini AI Inspector).
   - On the login screen or **Kamera** tab in ChickSight Mobile, tap **Pindai** or enter `http://<server-ip>:1880` and tap **Hubungkan Node-RED**.
