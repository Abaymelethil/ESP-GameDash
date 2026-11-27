# ESP GameDash

[Release Downloads](https://github.com/Abaymelethil/ESP-GameDash/releases/latest) | [License](LICENSE)

A custom multi-game loader for the ESP32 paired with a 1.8" ST7735 SPI display, a MicroSD card module, and 5 tactile buttons.

Instead of reflashing your board over USB every time you want to play a different sketch, this project uses the ESP32 partition table to keep the launcher permanently in the `factory` partition. Games live on a FAT32 MicroSD card as raw `.bin` files. When you select a title from the menu, the launcher flashes it into the `app0` partition and reboots into it. If you select the same game again later, it starts immediately without reflashing.

To switch games, hold **UP + DOWN + SELECT** for 1.5 seconds in any running game to boot back to the launcher menu.

---

## Quick Start (Pre-compiled Games)

If your hardware is already wired up, you don't need to compile the games yourself:

1. Grab **[esp-gamedash-sd-games.zip](https://github.com/Abaymelethil/ESP-GameDash/releases/latest/download/esp-gamedash-sd-games.zip)** from the releases page.
2. Unzip it directly to the root of a FAT32-formatted MicroSD card so the files sit in `/games/`.
3. Pop the SD card into your ESP32 board, flash the launcher once, and power on.

Individual `.bin` files are also available on the [Releases](https://github.com/Abaymelethil/ESP-GameDash/releases) page.

---

## Hardware and Pinout

Built on a standard 30-pin or 38-pin ESP32 Dev Module (4MB flash).

### ST7735 SPI TFT Display (160x128)
| Display Pin | ESP32 GPIO | Notes |
| :--- | :--- | :--- |
| VCC | 3.3V / 5V | Powers the display controller |
| GND | GND | Common ground |
| CS | GPIO 5 | TFT chip select |
| RESET / RST | GPIO 22 | Hardware reset |
| A0 / DC | GPIO 21 | Data / Command select |
| SDA / MOSI | GPIO 23 | VSPI MOSI |
| SCK / SCLK | GPIO 18 | VSPI Clock |
| LED / BL | GPIO 13 | Backlight pin (can also be tied straight to 3.3V) |

### MicroSD Card Module (SPI)
| SD Module Pin | ESP32 GPIO | Notes |
| :--- | :--- | :--- |
| VCC | 3.3V / 5V | Module power |
| GND | GND | Common ground |
| CS | GPIO 4 | SD card chip select |
| MOSI | GPIO 23 | Shared VSPI MOSI line |
| SCK / CLK | GPIO 18 | Shared VSPI Clock line |
| MISO | GPIO 19 | VSPI MISO line |

### Buttons and Buzzer
| Component | ESP32 GPIO | Notes |
| :--- | :--- | :--- |
| Button UP | GPIO 32 | Wire button between pin and GND (internal pull-up) |
| Button DOWN | GPIO 33 | Wire button between pin and GND (internal pull-up) |
| Button LEFT | GPIO 25 | Wire button between pin and GND (internal pull-up) |
| Button RIGHT | GPIO 26 | Wire button between pin and GND (internal pull-up) |
| Button SELECT | GPIO 27 | Wire button between pin and GND (internal pull-up) |
| Piezo Buzzer (+) | GPIO 16 | Buzzer signal (negative lead to GND) |

---

## MicroSD Card Setup

Format the card as FAT32 and place the `.bin` files inside a directory named `/games`:

```text
SD Card Root
└── games/
    ├── dino.bin
    ├── doom.bin
    ├── ebook reader.bin
    ├── flappy bird.bin
    ├── Formula One.bin
    ├── motoracer.bin
    ├── pacman.bin
    ├── snake.bin
    ├── subway.bin
    └── tetris.bin
```

---

## Installing the Launcher

The launcher only needs to be flashed over USB once.

1. Install `TFT_eSPI` in the Arduino IDE through the Library Manager.
2. Open `Arduino/libraries/TFT_eSPI/User_Setup.h` and configure it for the ST7735 on ESP32 (you can copy the provided [TFT_eSPI_User_Setup.h](TFT_eSPI_User_Setup.h) file).
3. Open `launcher/launcher.ino`. Keep `partitions.csv` in that same folder.
4. Set the Arduino IDE board settings:
   - Board: **ESP32 Dev Module**
   - CPU Frequency: **240MHz (WiFi/BT)**
   - Core Debug Level: **None**
   - Erase All Flash Before Sketch Upload: **Enabled**
   - Events Run On: **Core 1**
   - Flash Frequency: **80MHz**
   - Flash Mode: **QIO**
   - Flash Size: **4MB (32Mb)**
   - JTAG Adapter: **Disabled**
   - Arduino Runs On: **Core 1**
   - Partition Scheme: **Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)** (Arduino IDE will pick up the local `partitions.csv` in `launcher/` for the `factory` + `app0` layout)
   - PSRAM: **Disabled**
   - Upload Speed: **921600**
5. Hit Upload.

---

## Controls and Shortcuts

- **In the launcher menu**:
  - UP / DOWN: Move selection through the games list
  - LEFT / RIGHT: Page up / down
  - SELECT: Flash the highlighted game into `app0` and run it (or re-scan SD card if no games were found)
- **In any game**:
  - Return to menu: Hold **UP + DOWN + SELECT** together for ~1.5 seconds.
  - Audio mute: Triple-press **DOWN** quickly (supported in Flappy Bird, Pacman, and Snake). Mute state is saved in NVS across power cycles.

---

## Making Other Games Compatible

You can port almost any Arduino ESP32 sketch to run with this loader by adding `launcher_exit.h`:

1. Copy `games/tetris/launcher_exit.h` into your game sketch directory.
2. Include the header and call the exit chord helpers:
   ```cpp
   #include "launcher_exit.h"

   void setup() {
       exitChordAtBoot(); // First line in setup: allows escaping a crash loop at power-on
       // ... your setup code ...
   }

   void loop() {
       exitChordCheck();  // Top of loop: polls for the exit key combination
       // ... your loop code ...
   }
   ```
3. In Arduino IDE, click **Sketch > Export Compiled Binary**.
4. Take `<sketch>.ino.bin` from the build output, rename it to something short (e.g. `mygame.bin`), and drop it into `/games/` on your SD card.

---

## Included Games

Source code and pre-compiled binaries are included for 7 titles:

- **Tetris**: Full falling-block implementation with score tracking and speed scaling.
- **Doom**: Lightweight 3D raycasting maze shooter.
- **Pacman**: Classic maze gameplay with ghost chase logic and buzzer SFX.
- **Flappy Bird**: Single-button flyer with physics, pipe spawning, and audio effects.
- **Moto Racer**: Top-down lane dodger with accelerating traffic.
- **Dino**: The classic side-scrolling obstacle jump game.
- **Snake**: Grid-based snake with food spawning and high score saving.

Pre-compiled binaries are also included in `sd_card/games/` for 3 additional titles:

- **Formula One** (`Formula One.bin`)
- **Subway** (`subway.bin`)
- **Ebook Reader** (`ebook reader.bin`) — Password: `readbooks`

---

## License

This project is licensed under the [MIT License](LICENSE).
