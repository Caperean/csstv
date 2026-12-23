# CSSTV ABI Documentation

## Version
- ABI Version: 1.0
- Library Version: 0.2.0
- Date: 2026

## Overview

This document describes the Application Binary Interface (ABI) for the CSSTV library. The ABI defines the binary compatibility guarantees between the library and applications that use it.

## Binary Compatibility Guarantees

### Stable ABI Components

The following ABI components are guaranteed to remain stable within the 0.1.x release series:

- **Public C API function signatures**
- **Public structure layouts** (csstv_encoder_t, csstv_decoder_t, csstv_image_t, csstv_txrx_t when enabled)
- **Alignment requirements** (16-byte alignment for encoder/decoder handles)
- **Storage sizes** (CSSTV_ENCODER_STORAGE_SIZE, CSSTV_DECODER_STORAGE_SIZE)
- **Enum values** (csstv_mode_t, csstv_pixel_format_t, csstv_status_t)
- **Public constants and macros**

### Unstable ABI Components

The following are NOT guaranteed to remain stable:

- **Internal C++ class layouts** (EncoderState, DecoderState, ModeDriver)
- **Private structure fields**
- **Vtable layouts** (may change with compiler/optimization level)
- **Internal function names** (not part of public API)
- **Compiler-specific optimizations**

## Type Definitions

### Encoder Handle

```c
typedef struct {
    csstv_encoder_alignment_t alignment;
    uint8_t storage[CSSTV_ENCODER_STORAGE_SIZE];
} csstv_encoder_t;
```

**Properties:**
- Size: 512 bytes (CSSTV_ENCODER_STORAGE_SIZE)
- Alignment: 16 bytes (minimum, enforced by csstv_encoder_alignment_t)
- Placement: Stack-allocated or embedded in caller-owned storage
- Lifetime: Managed by caller via init/deinit functions

**Storage Layout:**
```
Offset 0-15:    alignment (csstv_encoder_alignment_t)
Offset 16-511:  storage (internal state)
```

### Decoder Handle

```c
typedef struct {
    csstv_decoder_alignment_t alignment;
    uint8_t storage[CSSTV_DECODER_STORAGE_SIZE];
} csstv_decoder_t;
```

**Properties:**
- Size: 4096 bytes (CSSTV_DECODER_STORAGE_SIZE)
- Alignment: 16 bytes (minimum, enforced by csstv_decoder_alignment_t)
- Placement: Stack-allocated or embedded in caller-owned storage
- Lifetime: Managed by caller via init/deinit functions

**Storage Layout:**
```
Offset 0-15:    alignment (csstv_decoder_alignment_t)
Offset 16-4111: storage (internal state)
```

### Image Structure

```c
typedef struct {
    uint16_t width;
    uint16_t height;
    csstv_pixel_format_t format;
    size_t stride;
    uint8_t *data;
} csstv_image_t;
```

**Properties:**
- Size: 24 bytes (on 64-bit platforms)
- Alignment: Default (8 bytes on 64-bit)
- Placement: Caller-owned memory
- Lifetime: Must remain valid during encoder/decoder operations

**Storage Layout (64-bit):**
```
Offset 0-1:     width (uint16_t)
Offset 2-3:     height (uint16_t)
Offset 4-7:     format (csstv_pixel_format_t)
Offset 8-15:    stride (size_t)
Offset 16-23:   data (uint8_t*)
```

## TX/RX Handle (Optional)

TX/RX support is compiled only when `CSSTV_ENABLE_TXRX=1`.

```c
typedef struct {
    csstv_txrx_alignment_t alignment;
    uint8_t storage[CSSTV_TXRX_STORAGE_SIZE];
} csstv_txrx_t;
```

**Properties:**
- Size: `CSSTV_TXRX_STORAGE_SIZE` bytes (512 by default)
- Alignment: 16 bytes
- Placement: Stack-allocated or embedded in caller-owned storage
- Lifetime: Managed by caller via `csstv_txrx_init()` / `csstv_txrx_deinit()`

I2S platform drivers accept `csstv_txrx_i2s_config_t` through
`csstv_txrx_init_ex()`. ESP32 parts (ESP32, S2, S3, C3, C6, H2) use the
GPIO/DMA fields. STM32 HAL
drivers use `handle` as an initialized `I2S_HandleTypeDef *` and ignore the
GPIO fields. RP2040/RP2350 use the GPIO fields (`bclk_gpio`, `ws_gpio`,
and `dout_gpio`/`din_gpio` for the serial-data pin) and ignore `handle`;
defaults are BCLK=GP7, WS=GP8, SD=GP6, and the PIO side-set requires
`ws == bclk + 1`. nRF52/nRF53 use the GPIO fields mapped to the I2S
pins (`bclk`->SCK, `ws`->LRCK, `mclk`->MCK, `dout`->SDOUT, `din`->SDIN;
P0 pins 0-31, defaults SCK=4, LRCK=5, MCK=unconnected, SDOUT=6,
SDIN=7) and ignore `handle`. GPIO fields may use `CSSTV_TXRX_GPIO_DEFAULT` for the
driver's board default or `CSSTV_TXRX_GPIO_UNUSED` for optional unused
signals. `csstv_txrx_i2s_config_init()` initializes the structure to
driver defaults.

PWM TX and ADC RX drivers are provided per target. AVR coverage:

- **PWM TX:** ATmega328/P, ATmega2560, ATmega32U4 (Timer0 sample tick +
  Timer2/Timer4 PWM carrier), ATmega8 (Timer1 CTC sample tick + Timer2 PWM
  on PB3), ATtiny25/45/85/84/44/24 (Timer1 CTC sample tick + Timer0 Fast PWM on
  OC0B/PB1). Note: on the ATtiny parts, PWM TX and ADC RX both need
  Timer0, so only one direction can run at a time.
- **ADC RX:** the same ATmega parts (Timer1-triggered ADC), ATmega8
  (Timer1 COMPB software trigger), and the classic ATtiny family
  ATtiny13/13A/25/45/85/84/44/24 (Timer0 Compare Match A hardware
  auto-trigger). Other AVR parts (e.g. ATtiny1616, ATmega4809) return
  `CSSTV_ERROR_UNSUPPORTED_MODE`.

RISC-V coverage:

- **CH32V003** (WCH EVT `ch32v00x` SPL): PWM TX on TIM1_CH1/PD2 with TIM2
  update-tick sample clock; ADC RX on ADC1 channel 0 (PA2) with TIM2
  update-tick sampling. TX and RX share TIM2's update IRQ, so only one
  direction should run at a time. Requires the EVT peripheral library and
  `__enable_irq()` (called by `start()`).
- **CH32V203 / CH32V208** (WCH EVT `ch32v20x` SPL): same architecture —
  PWM TX on TIM1_CH1/PA8, ADC RX on ADC1 channel 0 (PA0), TIM2 update-tick
  sample clock shared between TX and RX. Requires a build define such as
  `-DCH32V203` or `-DCH32V20x` plus the EVT peripheral library.
- **CH32V307 / CH32V305** (WCH EVT `ch32v30x` SPL): same architecture —
  PWM TX on TIM1_CH1/PA8, ADC RX on ADC1 channel 0 (PA0), TIM2 update-tick
  sample clock shared between TX and RX. Requires a build define such as
  `-DCH32V307` or `-DCH32V30x` plus the EVT peripheral library.
- **ESP32 / ESP32-S2 / ESP32-S3 / ESP32-C3 / ESP32-C6 / ESP32-H2**: I2S via
  ESP-IDF (see above).
- Other RISC-V parts (GD32VF103, BL602/702, K210, SiFive)
  still use the generic PWM/ADC skeleton drivers pending vendor SDK
  integration; K210 additionally needs FPIOA pin mux + DMA for I2S.

Raspberry Pi family coverage:

- **RP2040 / RP2350** (Pico SDK): PWM TX on a hardware PWM slice
  (default GP15) with TIMER0 alarm sample clock; ADC RX on the hardware
  ADC (default GP26/ADC0) with TIMER1 alarm sample clock; I2S via a PIO
  state machine plus two chained DMA channels (16-bit mono, L/R
  duplicated on TX; 32-bit left-justified words on RX). TX and RX use
  separate timers/PIOs, so full duplex is possible. Requires the Pico SDK
  (`LIB_PICO_PLATFORM`/`PICO_RP2040`/`PICO_RP2350`). Only one I2S
  instance per direction is supported.
- **Raspberry Pi OS (Zero/1/2/3/4/5) and other Linux**: I2S-class audio
  via ALSA (`snd_pcm_open` on the `default` device, S16_LE mono). Enabled
  by `CSSTV_ENABLE_ALSA` (default ON on Linux) and links `-lasound`.
  Blocking API — feed it from an audio thread for real-time use.

## Mode Information

```c
typedef struct {
    csstv_mode_t mode;
    uint16_t width;
    uint16_t height;
    uint32_t duration_ms;
} csstv_mode_info_t;
```

**Properties:**
- Size: 12 bytes
- Alignment: Default (4 bytes)
- Placement: Stack-allocated or caller-owned

**Storage Layout:**
```
Offset 0-3:     mode (csstv_mode_t)
Offset 4-5:     width (uint16_t)
Offset 6-7:     height (uint16_t)
Offset 8-11:    duration_ms (uint32_t)
```

## Storage Requirements

### Encoder Storage

**Minimum Size:** 512 bytes
**Actual Usage:** ~300-400 bytes depending on mode
**Padding:** Reserved for future expansion

**Memory Usage Breakdown:**
- EncoderState structure: ~120 bytes
- ModeDriver (PD): ~250-350 bytes
- Alignment padding: ~16 bytes
- Reserved space: ~100+ bytes

### Decoder Storage

**Minimum Size:** 4096 bytes
**Actual Usage:** ~3500-3800 bytes depending on mode
**Padding:** Reserved for future expansion

**Memory Usage Breakdown:**
- DecoderState structure: ~120 bytes
- DecoderDriver (PD): ~3000-3500 bytes
- Per-line buffers (PD290): ~2800 bytes
- Alignment padding: ~16 bytes
- Reserved space: ~200+ bytes

## Alignment Requirements

### Encoder Handle
- **Minimum Alignment:** 16 bytes
- **Recommended:** 16 bytes
- **Enforced by:** csstv_encoder_alignment_t union

### Decoder Handle
- **Minimum Alignment:** 16 bytes
- **Recommended:** 16 bytes
- **Enforced by:** csstv_decoder_alignment_t union

### Image Data
- **Minimum Alignment:** No specific requirement
- **Recommended:** Natural alignment for pixel format
- **Notes:** 1-byte alignment for grayscale, 4-byte for RGB888 recommended

## Platform-Specific Notes

### x86-64 (Linux, Windows, macOS)
- **Pointer Size:** 8 bytes
- **Size_t:** 8 bytes
- **Alignment:** 16 bytes for encoder/decoder handles
- **Endianness:** Little-endian

### x86-32 (Linux, Windows)
- **Pointer Size:** 4 bytes
- **Size_t:** 4 bytes
- **Alignment:** 16 bytes for encoder/decoder handles
- **Endianness:** Little-endian

### ARM (32-bit, 64-bit)
- **Pointer Size:** 4 bytes (32-bit), 8 bytes (64-bit)
- **Size_t:** 4 bytes (32-bit), 8 bytes (64-bit)
- **Alignment:** 16 bytes for encoder/decoder handles
- **Endianness:** Little-endian (typically)

### AVR (8-bit)
- **Pointer Size:** 2 bytes (near), 3 bytes (far)
- **Size_t:** 2 bytes
- **Alignment:** Natural (1-2 bytes)
- **Endianness:** Little-endian
- **Special:** Uses freestanding C headers only

### RISC-V (32-bit, 64-bit)
- **Pointer Size:** 4 bytes (32-bit), 8 bytes (64-bit)
- **Size_t:** 4 bytes (32-bit), 8 bytes (64-bit)
- **Alignment:** 16 bytes for encoder/decoder handles
- **Endianness:** Little-endian (typically)
- **Special:** Uses freestanding C headers with picolibc

## Compiler Compatibility

### Supported Compilers
- **GCC:** 7.0+
- **Clang:** 5.0+
- **MSVC:** 2017+
- **Arm CC:** 6.0+

### C++ Standard
- **Required:** C++17
- **ABI Impact:** Inline placement new, alignas, constexpr

### C Standard
- **Required:** C99 (for public API)
- **ABI Impact:** Struct layout, enum values

## Versioning Policy

### Semantic Versioning
- **Major (X):** Breaking ABI changes
- **Minor (X.Y):** New features, ABI compatible
- **Patch (X.Y.Z):** Bug fixes, ABI compatible

### Current ABI Version: 1.0
Compatible with library versions 0.1.0 through 0.2.x

### ABI Breaking Changes
The following require a major version bump:
- Changing csstv_encoder_t or csstv_decoder_t size
- Changing csstv_image_t layout
- Adding/removing public enum values
- Changing function signatures
- Changing alignment requirements

### ABI Compatible Changes
The following do NOT require a major version bump:
- Adding new public functions
- Increasing storage sizes (reserved space)
- Bug fixes in implementation
- Performance optimizations
- Adding new modes

## Dynamic Linking Considerations

### Symbol Visibility
- **Public API:** Exported symbols (csstv_*)
- **Internal API:** Hidden symbols (csstv::*)
- **C++ Namespaces:** Mangled, not part of C ABI

### Exported Symbols
```
csstv_encoder_init
csstv_encoder_init_auto
csstv_encoder_set_image
csstv_encoder_read
csstv_encoder_finished
csstv_encoder_reset
csstv_encoder_deinit
csstv_decoder_init
csstv_decoder_init_auto
csstv_decoder_set_image
csstv_decoder_write
csstv_decoder_finished
csstv_decoder_get_image
csstv_decoder_reset
csstv_decoder_deinit
csstv_decoder_get_detected_mode
csstv_txrx_i2s_config_init
csstv_txrx_init
csstv_txrx_init_ex
csstv_txrx_start
csstv_txrx_stop
csstv_txrx_write
csstv_txrx_read
csstv_txrx_is_running
csstv_txrx_available
csstv_txrx_deinit
csstv_mode_supported
csstv_mode_get_info
csstv_version_string
```

### Static Linking
- **Recommended:** Yes (no external dependencies)
- **Benefits:** No ABI concerns, smaller binaries
- **Notes:** Library is designed for static linking

## Memory Safety

### No Heap Allocation
- **Encoder:** All memory in stack/storage
- **Decoder:** All memory in stack/storage
- **Runtime:** No malloc/free/new/delete

### Placement Construction
- **Pattern:** `new (storage) Type(...)` for internal objects
- **Destruction:** Explicit destructor calls
- **Benefits:** Deterministic memory usage, no fragmentation

### Thread Safety
- **Current:** Not thread-safe
- **Usage:** One encoder/decoder per thread
- **Future:** May add thread-safe variants

## Testing ABI Compatibility

### ABI Verification Tests
- Structure size checks
- Alignment checks
- Field offset verification
- Enum value validation

### Cross-Platform Testing
- x86-64 (Linux, Windows, macOS)
- x86-32 (Linux, Windows)
- ARM (32-bit, 64-bit)
- AVR (8-bit)
- RISC-V (32-bit, 64-bit)

### Compiler Testing
- GCC multiple versions
- Clang multiple versions
- MSVC multiple versions
- Cross-compilation

## Recommendations for Users

### Static Linking
```c
// Recommended: Stack allocation
csstv_encoder_t encoder;
csstv_status_t status = csstv_encoder_init(&encoder, CSSTV_MODE_PD50, 48000);
```

### Version Checking
```c
// Check library version before use
const char *version = csstv_version_string();
// Compare against expected version
```

### Storage Management
```c
// Ensure sufficient storage
static_assert(sizeof(csstv_encoder_t) >= CSSTV_ENCODER_STORAGE_SIZE);
static_assert(alignof(csstv_encoder_t) >= 16);
```

### Error Handling
```c
// Always check return values
csstv_status_t status = csstv_encoder_init(&encoder, mode, rate);
if (status != CSSTV_OK) {
    // Handle error
}
```

