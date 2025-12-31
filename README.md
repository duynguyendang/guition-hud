# Guition HUD: Advanced Smart Automotive Head-Up Display

**Guition HUD** is a high-performance, DIY smart Head-Up Display system designed for modern vehicles. Built on the **ESP32-S3** platform using the **Guition** development board, this project leverages the **LVGL** graphics library and the **ChronosESP32** framework to deliver a seamless, glanceable interface for drivers.

## 🌟 Key Features

* **Real-time Navigation Sync:** Decodes 1bpp bitmaps directly from Google Maps and Waze via the Chronos protocol. Features a custom **Neon Soft-Glow** rendering engine that smooths out bitmap scaling for a premium look on glass.
* **Intelligent Notification Diary:** A dedicated message panel that serves as a "Notification History." Supports touch gestures (swipe left/right) to browse through the last 10 synced notifications (Zalo, Messenger, SMS, etc.).
* **Memory-Stable Architecture:** Utilizes a **Circular Buffer** and **Static Memory Allocation** for message storage to prevent heap fragmentation, ensuring the system can run for days without crashing.
* **Glanceable Driving UI:** Optimized layout featuring high-contrast Montserrat fonts for speed (km/h) and distance (m/km), allowing drivers to absorb information in under one second.
* **Dynamic Visual Alerts:** Color-coded navigation cues (Cyan for cruising, Gold for urgent turns) and a specialized **Urgent Blink** mode when within 50 meters of a maneuver.
* **Professional UX:** Includes a custom Neon Splash Screen, real-time Bluetooth connection status, and phone battery monitoring.

## 🛠️ Hardware Requirements

* **Controller:** Guition ESP32-S3 (with optional PSRAM support).
* **Display:** 4.3" NV3041A QSPI Screen (480x272 resolution).
* **Touch:** GT911 Capacitive Touch Panel.
* **Connectivity:** Bluetooth Low Energy (BLE).

## 💻 Software Stack

* **Framework:** Arduino IDE / ESP-IDF.
* **Graphics Library:** [LVGL v8.x](https://lvgl.io/).
* **Communication:** [ChronosESP32 Library](https://github.com/fbiego/chronos-esp32) (BLE watch protocol).
* **Display Driver:** Arduino_GFX.
* **Touch Driver:** TAMC_GT911.

## 🚀 System Logic

1. **Boot:** Professional splash screen initialization.
2. **Sync:** Pairs with a smartphone via the Chronos App (Android/iOS).
3. **Process:** * **Navigation:** Prioritizes active navigation data for arrow rendering.
* **Notifications:** Parses incoming BLE packets into a static message diary.


4. **Display:** Renders a split-screen interface (200px Nav | 270px Messaging) with a custom canvas for anti-aliased iconography.

This is a comprehensive project description and setup guide for the **Guition HUD**. It incorporates the latest "SOTA" code logic, memory optimizations, and professional UI features we’ve developed.

---

## 🚀 Getting Started

### 1. Hardware Assembly

* **Board:** Guition ESP32-S3 (4.3" NV3041A QSPI Screen).
* **Touch:** Ensure the GT911 touch ribbon is securely connected.
* **Power:** Use a stable 5V source (ideally from the car's 12V-to-5V step-down converter).

### 2. Software Prerequisites

Install the following libraries via the Arduino Library Manager:

* **ChronosESP32** (by Felix Biego)
* **LVGL** (v8.3.x recommended)
* **Arduino_GFX_Library**
* **TAMC_GT911**

### 3. LVGL Configuration (`lv_conf.h`)

Open your `lv_conf.h` file and ensure the following are enabled:

```cpp
#define LV_COLOR_DEPTH 16
#define LV_FONT_MONTSERRAT_48 1  // Required for Speed/Distance
#define LV_USE_CANVAS 1          // Required for Neon Icons

```

### 4. Upload & Pairing

1. Compile and upload the code provided below.
2. Install the **Chronos** app on your smartphone 
  * [Android](https://play.google.com/store/apps/details?id=com.fbiego.chronos) 
  * [iOS](https://www.google.com/search?q=https://apps.apple.com/us/app/chronos-wear/id1593026338).

3. Open the app, scan for **"CHRONOS_HUD_V6"**, and pair.
4. Enable **Notification Access** and **Navigation Service** in the app settings.

---