// TFT_eSPI User_Setup.h for ESP GameDash (1.8" ST7735 160x128 SPI TFT)
// Copy this configuration into your Arduino/libraries/TFT_eSPI/User_Setup.h

#define ST7735_DRIVER
#define TFT_WIDTH  128
#define TFT_HEIGHT 160

// Pick your specific ST7735 tab color if colors are inverted/shifted:
#define ST7735_REDTAB
// #define ST7735_BLACKTAB
// #define ST7735_GREENTAB

// Pin Definitions for ESP32
#define TFT_MISO 19
#define TFT_MOSI 23
#define TFT_SCLK 18
#define TFT_CS    5
#define TFT_DC   21
#define TFT_RST  22
#define TFT_BL   13
#define TFT_BACKLIGHT_ON HIGH

// Fonts to load
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT

// High speed SPI
#define SPI_FREQUENCY  40000000
#define SPI_READ_FREQUENCY  20000000
