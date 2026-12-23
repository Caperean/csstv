#ifndef CSSTV_H
#define CSSTV_H

/*
 * csstv - SSTV encode/decode library
 *
 * Version 0.2.0

 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "csstv_config.h"


#if defined(__cplusplus)
#define CSSTV_ALIGNAS(n) alignas(n)
#elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
#include <stdalign.h>
#define CSSTV_ALIGNAS(n) _Alignas(n)
#else
#define CSSTV_ALIGNAS(n)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ========================================================================== */
/* Version                                                                    */
/* ========================================================================== */

#define CSSTV_VERSION_MAJOR 0U
#define CSSTV_VERSION_MINOR 2U
#define CSSTV_VERSION_PATCH 0U

#define CSSTV_VERSION_NUMBER \
    ((CSSTV_VERSION_MAJOR * 10000U) + \
     (CSSTV_VERSION_MINOR * 100U) + \
     CSSTV_VERSION_PATCH)

/* ========================================================================== */
/* Status                                                                     */
/* ========================================================================== */

typedef enum
{
    CSSTV_OK = 0,

    CSSTV_ERROR = -1,
    CSSTV_ERROR_NULL = -2,
    CSSTV_ERROR_INVALID_ARGUMENT = -3,
    CSSTV_ERROR_INVALID_MODE = -4,
    CSSTV_ERROR_UNSUPPORTED_MODE = -5,
    CSSTV_ERROR_INVALID_IMAGE = -6,
    CSSTV_ERROR_INVALID_SAMPLE_RATE = -7,
    CSSTV_ERROR_NOT_INITIALIZED = -8,
    CSSTV_ERROR_NOT_READY = -9,
    CSSTV_ERROR_BUSY = -10,
    CSSTV_ERROR_INVALID_PARAM = -11

} csstv_status_t;

/* ========================================================================== */
/* Mode                                                                       */
/* ========================================================================== */


typedef uint16_t csstv_mode_t;

/* -------------------------------------------------------------------------- */
/* PD family                                                                  */
/* -------------------------------------------------------------------------- */

#define CSSTV_MODE_PD50  ((csstv_mode_t)0x0101U)
#define CSSTV_MODE_PD90  ((csstv_mode_t)0x0102U)
#define CSSTV_MODE_PD120 ((csstv_mode_t)0x0103U)
#define CSSTV_MODE_PD160 ((csstv_mode_t)0x0104U)
#define CSSTV_MODE_PD180 ((csstv_mode_t)0x0105U)
#define CSSTV_MODE_PD240 ((csstv_mode_t)0x0106U)
#define CSSTV_MODE_PD290 ((csstv_mode_t)0x0107U)

/* -------------------------------------------------------------------------- */
/* Robot family                                                               */
/* -------------------------------------------------------------------------- */

/*
 * Robot B&W modes. Each has three VIS variants (one per R/G/B component
 * use); csstv transmits the green-component code and decodes all three.
 */
#define CSSTV_MODE_ROBOT_BW8  ((csstv_mode_t)0x0201U)
#define CSSTV_MODE_ROBOT_BW12 ((csstv_mode_t)0x0202U)
#define CSSTV_MODE_ROBOT_BW24 ((csstv_mode_t)0x0203U)
#define CSSTV_MODE_ROBOT_BW36 ((csstv_mode_t)0x0204U)

/* Robot color modes (YUV, sequential or interleaved chroma). */
#define CSSTV_MODE_ROBOT_C12  ((csstv_mode_t)0x0205U)
#define CSSTV_MODE_ROBOT_C24  ((csstv_mode_t)0x0206U)
#define CSSTV_MODE_ROBOT_C36  ((csstv_mode_t)0x0207U)
#define CSSTV_MODE_ROBOT_C72  ((csstv_mode_t)0x0208U)

/* ========================================================================== */
/* Pixel format                                                               */
/* ========================================================================== */

typedef enum
{
    CSSTV_PIXEL_GRAY8 = 0,
    CSSTV_PIXEL_RGB888,
    CSSTV_PIXEL_BGR888,
    CSSTV_PIXEL_RGB565

} csstv_pixel_format_t;

/* ========================================================================== */
/* Image                                                                      */
/* ========================================================================== */



typedef struct
{
    const void *data;

    uint16_t width;
    uint16_t height;

   
    size_t stride;

    csstv_pixel_format_t format;

} csstv_image_t;

/* ========================================================================== */
/* Mode information                                                           */
/* ========================================================================== */

typedef struct
{
    csstv_mode_t mode;

    uint16_t width;
    uint16_t height;

    /*
     * Nominal SSTV transmission time in milliseconds.
     */
    uint32_t duration_ms;

} csstv_mode_info_t;

/*
 * Special mode value for automatic mode selection.
 * Used with csstv_encoder_init_auto() and csstv_decoder_init_auto().
 */
#define CSSTV_MODE_AUTO ((csstv_mode_t)0x0000)

/* ========================================================================== */
/* PCM                                                                        */
/* ========================================================================== */

typedef int16_t csstv_sample_t;

/* ========================================================================== */
/* Encoder                                                                    */
/* ========================================================================== */

#if CSSTV_ENABLE_ENCODER


 // Encoder storage.


#ifndef CSSTV_ENCODER_STORAGE_SIZE
#define CSSTV_ENCODER_STORAGE_SIZE 512U
#endif

typedef union
{
    uint64_t u64;
    void *pointer;
    long double long_double;
    CSSTV_ALIGNAS(16) unsigned char force_alignment;

} csstv_encoder_alignment_t;


typedef struct
{
    csstv_encoder_alignment_t alignment;

    uint8_t storage[CSSTV_ENCODER_STORAGE_SIZE];

} csstv_encoder_t;

/* ========================================================================== */
/* Encoder initialization                                                     */
/* ========================================================================== */


csstv_status_t csstv_encoder_init(
    csstv_encoder_t *encoder,
    csstv_mode_t mode,
    uint32_t sample_rate
);

/*
 * Initialize encoder with automatic mode selection based on image dimensions.
 * Mode is selected automatically when csstv_encoder_set_image() is called.
 * This is equivalent to calling csstv_encoder_init() with CSSTV_MODE_AUTO.
 */
csstv_status_t csstv_encoder_init_auto(
    csstv_encoder_t *encoder,
    uint32_t sample_rate
);

/* ========================================================================== */
/* Image                                                                      */
/* ========================================================================== */


csstv_status_t csstv_encoder_set_image(
    csstv_encoder_t *encoder,
    const csstv_image_t *image
);

/* ========================================================================== */
/* Streaming output                                                           */
/* ========================================================================== */

csstv_status_t csstv_encoder_read(
    csstv_encoder_t *encoder,
    csstv_sample_t *samples,
    size_t capacity,
    size_t *written
);

/* ========================================================================== */
/* Encoder state                                                              */
/* ========================================================================== */


bool csstv_encoder_finished(
    const csstv_encoder_t *encoder
);


csstv_status_t csstv_encoder_reset(
    csstv_encoder_t *encoder
);

void csstv_encoder_deinit(
    csstv_encoder_t *encoder
);

#endif /* CSSTV_ENABLE_ENCODER */

/* ========================================================================== */
/* Decoder                                                                    */
/* ========================================================================== */

#if CSSTV_ENABLE_DECODER


#ifndef CSSTV_DECODER_STORAGE_SIZE
#define CSSTV_DECODER_STORAGE_SIZE 4096U
#endif

typedef union
{
    uint64_t u64;
    void *pointer;
    long double long_double;
    CSSTV_ALIGNAS(16) unsigned char force_alignment;

} csstv_decoder_alignment_t;


typedef struct
{
    csstv_decoder_alignment_t alignment;

    uint8_t storage[CSSTV_DECODER_STORAGE_SIZE];

} csstv_decoder_t;

/* ========================================================================== */
/* Decoder initialization                                                     */
/* ========================================================================== */


csstv_status_t csstv_decoder_init(
    csstv_decoder_t *decoder,
    csstv_mode_t mode,
    uint32_t sample_rate
);

/*
 * Initialize decoder with automatic mode detection from VIS header.
 * Mode is detected automatically when audio samples are processed.
 * This is equivalent to calling csstv_decoder_init() with CSSTV_MODE_AUTO.
 */
csstv_status_t csstv_decoder_init_auto(
    csstv_decoder_t *decoder,
    uint32_t sample_rate
);

/*
 * Get the automatically detected mode (only valid after successful decoding).
 * Returns CSSTV_MODE_AUTO if no mode has been detected yet.
 */
csstv_mode_t csstv_decoder_get_detected_mode(
    const csstv_decoder_t *decoder
);

/* ========================================================================== */
/* Image                                                                      */
/* ========================================================================== */

/*
 * Bind a caller-owned RGB888 output buffer. Dimensions must match the
 * selected mode. The buffer is filled as samples are written.
 */
csstv_status_t csstv_decoder_set_image(
    csstv_decoder_t *decoder,
    const csstv_image_t *image
);

/* ========================================================================== */
/* Streaming input                                                           */
/* ========================================================================== */

csstv_status_t csstv_decoder_write(
    csstv_decoder_t *decoder,
    const csstv_sample_t *samples,
    size_t count,
    size_t *consumed
);

/* ========================================================================== */
/* Decoder state                                                              */
/* ========================================================================== */


bool csstv_decoder_finished(
    const csstv_decoder_t *decoder
);


csstv_status_t csstv_decoder_get_image(
    csstv_decoder_t *decoder,
    csstv_image_t *image
);


csstv_status_t csstv_decoder_reset(
    csstv_decoder_t *decoder
);

void csstv_decoder_deinit(
    csstv_decoder_t *decoder
);

#endif /* CSSTV_ENABLE_DECODER */

/* ========================================================================== */
/* TX/RX (Embedded Audio)                                                     */
/* ========================================================================== */

#if CSSTV_ENABLE_TXRX

/*
 * TX/RX driver type selection
 */
typedef enum
{
    CSSTV_TXRX_DRIVER_NONE = 0,
    CSSTV_TXRX_DRIVER_PWM,      /* PWM/Timer-based (most MCUs) */
    CSSTV_TXRX_DRIVER_ADC,      /* ADC-based input */
    CSSTV_TXRX_DRIVER_I2S,      /* I2S audio interface */
    CSSTV_TXRX_DRIVER_CUSTOM    /* User-provided driver */
} csstv_txrx_driver_type_t;

/*
 * GPIO values for platform-specific TX/RX configuration.
 * CSSTV_TXRX_GPIO_UNUSED disables an optional signal.
 * CSSTV_TXRX_GPIO_DEFAULT asks the driver to use its board default.
 */
#define CSSTV_TXRX_GPIO_UNUSED  ((int32_t)-1)
#define CSSTV_TXRX_GPIO_DEFAULT ((int32_t)-2)

/*
 * I2S TX/RX configuration.
 *
 * ESP32-C3/C6 ESP-IDF drivers use the GPIO/DMA fields. STM32 HAL drivers
 * use handle as an initialized I2S_HandleTypeDef* and ignore the GPIO
 * fields. GPIO fields may be set to CSSTV_TXRX_GPIO_DEFAULT to select the
 * driver's default pinout or CSSTV_TXRX_GPIO_UNUSED when the signal is not
 * required by the connected codec.
 */
typedef struct
{
    void *handle;

    int32_t bclk_gpio;
    int32_t ws_gpio;
    int32_t dout_gpio;
    int32_t din_gpio;
    int32_t mclk_gpio;

    uint32_t dma_desc_num;
    uint32_t dma_frame_num;
    uint32_t timeout_ms;

    bool invert_mclk;
    bool invert_bclk;
    bool invert_ws;

} csstv_txrx_i2s_config_t;

/*
 * Initialize an I2S configuration with driver-default values.
 */
void csstv_txrx_i2s_config_init(
    csstv_txrx_i2s_config_t *config
);

/*
 * TX/RX handle for embedded audio I/O
 */
#ifndef CSSTV_TXRX_STORAGE_SIZE
#define CSSTV_TXRX_STORAGE_SIZE 512U
#endif

typedef union
{
    uint64_t u64;
    void *pointer;
    long double long_double;
    CSSTV_ALIGNAS(16) unsigned char force_alignment;

} csstv_txrx_alignment_t;

typedef struct
{
    csstv_txrx_alignment_t alignment;

    uint8_t storage[CSSTV_TXRX_STORAGE_SIZE];

} csstv_txrx_t;

/*
 * Initialize TX/RX driver with automatic mode selection.
 * driver_type: Type of driver to use (PWM, ADC, I2S, or CUSTOM)
 * direction: TX (transmit) or RX (receive)
 * sample_rate: Audio sample rate (e.g., 8000, 16000, 48000 Hz)
 * buffer_size: Buffer size in samples
 */
csstv_status_t csstv_txrx_init(
    csstv_txrx_t *txrx,
    csstv_txrx_driver_type_t driver_type,
    int direction,  /* 0 for TX, 1 for RX */
    uint32_t sample_rate,
    uint32_t buffer_size
);

/*
 * Initialize TX/RX with driver-specific configuration.
 *
 * config/config_size are interpreted by the selected driver. For
 * CSSTV_TXRX_DRIVER_I2S, config must point to csstv_txrx_i2s_config_t
 * (or be NULL to use platform defaults).
 */
csstv_status_t csstv_txrx_init_ex(
    csstv_txrx_t *txrx,
    csstv_txrx_driver_type_t driver_type,
    int direction,  /* 0 for TX, 1 for RX */
    uint32_t sample_rate,
    uint32_t buffer_size,
    const void *config,
    size_t config_size
);

/*
 * Start TX/RX operation.
 */
csstv_status_t csstv_txrx_start(csstv_txrx_t *txrx);

/*
 * Stop TX/RX operation.
 */
csstv_status_t csstv_txrx_stop(csstv_txrx_t *txrx);

/*
 * Write samples for TX operation.
 */
csstv_status_t csstv_txrx_write(
    csstv_txrx_t *txrx,
    const csstv_sample_t *samples,
    size_t count,
    size_t *written
);

/*
 * Read samples for RX operation.
 */
csstv_status_t csstv_txrx_read(
    csstv_txrx_t *txrx,
    csstv_sample_t *samples,
    size_t capacity,
    size_t *consumed
);

/*
 * Check if TX/RX is running.
 */
bool csstv_txrx_is_running(const csstv_txrx_t *txrx);

/*
 * Get available samples (RX) or space (TX).
 */
size_t csstv_txrx_available(const csstv_txrx_t *txrx);

/*
 * Cleanup TX/RX driver.
 */
void csstv_txrx_deinit(csstv_txrx_t *txrx);

#endif /* CSSTV_ENABLE_TXRX */

/* ========================================================================== */
/* Mode information                                                           */
/* ========================================================================== */


bool csstv_mode_supported(
    csstv_mode_t mode
);


csstv_status_t csstv_mode_get_info(
    csstv_mode_t mode,
    csstv_mode_info_t *info
);

/* ========================================================================== */
/* Library information                                                        */
/* ========================================================================== */


const char *csstv_version_string(void);

/* ========================================================================== */
/* C++ ABI                                                                    */
/* ========================================================================== */

#ifdef __cplusplus
}
#endif

#endif /* CSSTV_H */