#include "csstv_txrx_driver.h"

#if CSSTV_ENABLE_TXRX

/* ARM platform detection (defines CSSTV_ARM_PLATFORM_*; harmless on
 * non-ARM targets, which fall through to CSSTV_ARM_PLATFORM_UNKNOWN). */
#include "../txrx/arm_hal.h"

namespace csstv {

/*
 * Platform-specific factory function implementations.
 *
 * PWM/ADC drivers are implemented for ARM, AVR, and RISC-V
 * (src/txrx/txrx_{pwm,adc}_{arm,avr,riscv,ch32v,rp2040}.cpp, compiled via glob).
 * All other targets get nullptr stubs, which makes
 * csstv_txrx_init() fail with CSSTV_ERROR_UNSUPPORTED_MODE.
 */

#if !defined(__arm__) && !defined(__AVR__) && !defined(__riscv)
TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    (void)driver_state;
    (void)driver_state_size;
    return nullptr;
}

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    (void)driver_state;
    (void)driver_state_size;
    return nullptr;
}
#endif

/*
 * I2S driver stub for targets without a platform implementation.
 * ESP32 parts use src/txrx/txrx_i2s_espidf.cpp, STM32 uses
 * src/txrx/txrx_i2s_stm32.cpp, RP2040/RP2350 use
 * src/txrx/txrx_i2s_rp2040.cpp, nRF52/nRF53 use
 * src/txrx/txrx_i2s_nrf52.cpp, and Linux uses
 * src/txrx/txrx_i2s_linux.cpp.
 */
#if !defined(CSSTV_ARM_PLATFORM_STM32) && \
    !defined(CSSTV_ARM_PLATFORM_RP2XXX) && \
    !defined(CSSTV_ARM_PLATFORM_NRF5X) && \
    (!defined(ESP_PLATFORM) || \
     (!defined(CONFIG_IDF_TARGET_ESP32) && !defined(CONFIG_IDF_TARGET_ESP32S2) && \
      !defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(CONFIG_IDF_TARGET_ESP32C3) && \
      !defined(CONFIG_IDF_TARGET_ESP32C6) && !defined(CONFIG_IDF_TARGET_ESP32H2))) && \
    !(defined(__linux__) && defined(CSSTV_ENABLE_ALSA))
TxRxDriver *create_i2s_txrx_driver(
    void *driver_state,
    size_t driver_state_size,
    const void *config,
    size_t config_size)
{
    (void)driver_state;
    (void)driver_state_size;
    (void)config;
    (void)config_size;
    return nullptr;
}
#endif

} /* namespace csstv */

#endif /* CSSTV_ENABLE_TXRX */
