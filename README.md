# CSSTV
A source code SSTV encode/decode library written for embedded systems.

## Modes
The current version of csstv supports the following modes for both
encoding and decoding:

**PD family**
- PD50, PD90, PD120, PD160, PD180, PD240, PD290

**Robot family**
- Robot BW8, BW12, BW24, BW36 (monochrome)
- Robot C12, C24, C36, C72 (color, YUV)

Encoding accepts GRAY8, RGB888, BGR888, and RGB565 input. Decoding writes
caller-owned RGB888 output buffers. 

Additional mode families may be added in future releases.

## Supported platforms
CSSTV builds on x86-32, x86-64, AVR, ARM Cortex-M, and RISC-V. TX/RX
audio drivers are provided per platform:

**x86-64 / Linux**
- I2S-class audio via ALSA (`CSSTV_ENABLE_ALSA`, default ON on Linux)
- Covers desktop and embedded Linux SBCs (incl. Raspberry Pi OS)

**AVR**
- PWM TX: ATmega328/P, ATmega2560, ATmega32U4, ATmega8, ATtiny25/45/85/84/44/24
- ADC RX: the same ATmega parts, ATmega8, and ATtiny13/13A/25/45/85/84/44/24
- ATtiny1616, ATmega4809 and other unlisted parts return
  `CSSTV_ERROR_UNSUPPORTED_MODE`

**ARM Cortex-M**
- RP2040 / RP2350 (Pico SDK, incl. Pico W / Pico 2):
  PWM TX, ADC RX, and I2S via PIO + DMA
- STM32 F1/F4/G0/G4/H7/U5 (STM32Cube HAL): I2S via `I2S_HandleTypeDef`
- nRF52840 / nRF52832 / nRF5340 (nrfx): I2S via the I2S peripheral + EasyDMA
- Other ARM targets fall back to generic driver skeletons

**RISC-V**
- ESP32, ESP32-S2/S3, ESP32-C3/C6, ESP32-H2 (ESP-IDF): I2S via
  `i2s_new_channel`
- CH32V003 (WCH EVT SPL): PWM TX + ADC RX (shared TIM2 tick; one
  direction at a time)
- CH32V203 / CH32V208 (WCH EVT `ch32v20x` SPL): PWM TX on PA8 + ADC RX
  on PA0, same shared-TIM2-tick design
- CH32V307 / CH32V305 (WCH EVT `ch32v30x` SPL): same design
- Other RISC-V parts (GD32VF103, BL602/702, K210, SiFive)
  use the generic PWM/ADC skeleton drivers pending vendor SDK integration

## Documentation
API - https://github.com/Caperean/csstv/blob/main/docs/API.md


