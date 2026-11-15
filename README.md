# ESP GameDash 🎮

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg?style=for-the-badge)](LICENSE)
[![Latest Release](https://img.shields.io/badge/Download-SD%20Card%20Games%20Pack-brightgreen?logo=arduino&style=for-the-badge)](https://github.com/Abaymelethil/ESP-GameDash/releases/latest)

A multi-game console dashboard and runtime loader for the **ESP32** with a 1.8" ST7735 SPI display, MicroSD card reader, and 5-button controller.

The launcher resides permanently in the ESP32's `factory` flash partition. Games are stored as standard `.bin` binaries on a FAT32 MicroSD card. When a game is selected, the loader flashes it into the `app0` runtime partition and boots into it. Holding **UP + DOWN + SELECT** in any game instantly reboots back to the launcher dashboard!

---

## 📥 Quick Download (Ready to Play)

You can grab the pre-compiled SD card games pack directly:

| Download | Description |
| :--- | :--- |
| **[📦 esp-gamedash-sd-games.zip](https://github.com/Abaymelethil/ESP-GameDash/releases/latest/download/esp-gamedash-sd-games.zip)** | Pre-compiled game binaries ready to extract to your SD card under `/games/` |

Visit the [**Releases Page**](https://github.com/Abaymelethil/ESP-GameDash/releases) for individual `.bin` files and changelogs.

---

## 🕹️ Included Games

The following 7 games are included with both full Arduino source code and pre-compiled `.bin` files:

1. **Tetris** – Smooth 60 FPS block puzzle game with scoring and level progression.
2. **Doom** – Raycasted 3D first-person shooter engine tailored for ST7735.
3. **Pacman** – Classic arcade maze game with ghost AI, sound effects, and dots.
4. **Flappy Bird** – Smooth side-scrolling obstacle game with piezo buzzer sound effects.
5. **Moto Racer** – High-speed top-down motorcycle obstacle avoider.
6. **Dino** – Classic Chrome-style infinite running and jumping cactus game.
7. **Snake** – Retro snake arcade game with score tracking and eat audio.

---

## 🔌 Hardware Wiring & Pinout

Built on a standard 30-pin or 38-pin **ESP32 Dev Module (4MB Flash)**.

### 1. 1.8" ST7735 SPI TFT Display (160×128)
| ST7735 Pin | ESP32 GPIO | Description |
| :--- | :--- | :--- |
| **VCC** | `3.3V` / `5V` | Display Power |
| **GND** | `GND` | Ground |
| **CS** | `GPIO 5` | TFT Chip Select |
| **RESET / RST**| `GPIO 22` | TFT Hardware Reset |
| **A0 / DC** | `GPIO 21` | Data / Command |
| **SDA / MOSI**| `GPIO 23` | VSPI MOSI |
| **SCK / SCLK**| `GPIO 18` | VSPI Clock |
| **LED / BL** | `GPIO 13` | Backlight control (or tie to 3.3V) |

### 2. MicroSD Card SPI Module
| MicroSD Pin | ESP32 GPIO | Description |
| :--- | :--- | :--- |
| **VCC** | `3.3V` / `5V` | Module Power |
| **GND** | `GND` | Ground |
| **CS** | `GPIO 4` | SD Chip Select |
| **MOSI** | `GPIO 23` | Shared VSPI MOSI |
| **SCK / CLK** | `GPIO 18` | Shared VSPI Clock |
| **MISO** | `GPIO 19` | VSPI MISO |

### 3. Controls & Audio
| Component | ESP32 GPIO | Wiring |
| :--- | :--- | :--- |
| **Button UP** | `GPIO 32` | Pushbutton to `GND` (Internal Pull-Up) |
| **Button DOWN** | `GPIO 33` | Pushbutton to `GND` (Internal Pull-Up) |
| **Button LEFT** | `GPIO 25` | Pushbutton to `GND` (Internal Pull-Up) |
| **Button RIGHT**| `GPIO 26` | Pushbutton to `GND` (Internal Pull-Up) |
| **Button SELECT**| `GPIO 27` | Pushbutton to `GND` (Internal Pull-Up) |
| **Piezo Buzzer (+)** | `GPIO 16` | Buzzer Positive (Negative to `GND`) |

---

## 💾 SD Card Setup

1. Format your MicroSD card as **FAT32**.
2. Create a folder named `/games` at the root of the card.
3. Copy the compiled `.bin` game files into `/games/`:
   ```text
   SD_CARD/
   └── games/
       ├── dino.bin
       ├── doom.bin
       ├── flappy_bird.bin
       ├── motoracer.bin
       ├── pacman.bin
       ├── snake.bin
       └── tetris.bin
   ```

---

## ⚡ Flashing the Launcher (One-time Setup)

1. Install the **[TFT_eSPI](https://github.com/Bodmer/TFT_eSPI)** library in the Arduino IDE.
2. Copy the contents of [`TFT_eSPI_User_Setup.h`](TFT_eSPI_User_Setup.h) into your `Arduino/libraries/TFT_eSPI/User_Setup.h`.
3. Open [`launcher/launcher.ino`](launcher/launcher.ino) in Arduino IDE.
4. Ensure [`launcher/partitions.csv`](launcher/partitions.csv) is in the same folder.
5. In **Tools**:
   - **Board**: `ESP32 Dev Module`
   - **Flash Size**: `4MB (32Mb)`
   - **Partition Scheme**: Custom (uses `partitions.csv`)
6. Upload over USB.

---

## 🎮 Navigation & Hotkeys

- **In the Launcher**:
  - `UP` / `DOWN`: Scroll through game list.
  - `LEFT` / `RIGHT`: Jump pages.
  - `SELECT`: Flash game to runtime slot and boot into game.
- **In Any Game**:
  - **Return to Launcher**: Hold **`UP` + `DOWN` + `SELECT`** simultaneously for 1.5 seconds.
  - **Mute / Unmute Audio**: Triple-press **`DOWN`** quickly in games supporting audio.

---

## 🛠️ Adding New Games

To make any Arduino ESP32 game compatible with ESP GameDash:
1. Copy [`launcher_exit.h`](games/tetris/launcher_exit.h) into your game's sketch folder.
2. In your sketch:
   ```cpp
   #include "launcher_exit.h"

   void setup() {
       exitChordAtBoot(); // First line in setup()
       // ... existing setup code ...
   }

   void loop() {
       exitChordCheck();  // Top of loop()
       // ... existing loop code ...
   }
   ```
3. In Arduino IDE: **Sketch** > **Export Compiled Binary**.
4. Take `<sketch>.ino.bin` from the build output, rename it (e.g. `mygame.bin`), and drop it onto the SD card in `/games/`!

---

## 📄 License

This project is open source and available under the [MIT License](LICENSE).
