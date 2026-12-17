#ifndef CSSTV_UTILS_H
#define CSSTV_UTILS_H

/*
 * CSSTV Utility Functions
 * 
 * Helper functions to reduce boilerplate code in projects using CSSTV
 * for classic radio signal transmission and reception.
 * 
 * These utilities handle common patterns like:
 * - Streaming encoder output to TX (transmit)
 * - Streaming RX input to decoder (receive)
 * - Complete encode-and-transmit operations
 * - Complete receive-and-decode operations
 */

#include "csstv.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ============================================================================
 * TX/RX Streaming Helpers
 * ============================================================================
 */

/*
 * Stream encoder output to TX driver.
 * 
 * This helper continuously reads samples from the encoder and writes them
 * to the TX driver until the encoder is finished.
 * 
 * Parameters:
 *   encoder: Encoder handle (must be initialized with image set)
 *   txrx: TX/RX handle (must be initialized as TX and started)
 *   buffer: Buffer for intermediate sample storage
 *   buffer_size: Size of buffer in samples
 * 
 * Returns:
 *   CSSTV_OK on success
 *   CSSTV_ERROR_NULL if any parameter is NULL
 *   CSSTV_ERROR_NOT_READY if encoder/decoder not ready
 *   Other error codes from encoder/txrx operations
 */
#if CSSTV_ENABLE_ENCODER && CSSTV_ENABLE_TXRX
csstv_status_t csstv_utils_stream_encoder_to_tx(
    csstv_encoder_t *encoder,
    csstv_txrx_t *txrx,
    csstv_sample_t *buffer,
    size_t buffer_size
);
#endif /* CSSTV_ENABLE_ENCODER && CSSTV_ENABLE_TXRX */

/*
 * Stream RX input to decoder.
 * 
 * This helper continuously reads samples from the RX driver and writes them
 * to the decoder until the decoder is finished.
 * 
 * Parameters:
 *   rx: TX/RX handle (must be initialized as RX and started)
 *   decoder: Decoder handle (must be initialized with image set)
 *   buffer: Buffer for intermediate sample storage
 *   buffer_size: Size of buffer in samples
 * 
 * Returns:
 *   CSSTV_OK on success
 *   CSSTV_ERROR_NULL if any parameter is NULL
 *   CSSTV_ERROR_NOT_READY if decoder/txrx not ready
 *   Other error codes from decoder/txrx operations
 */
#if CSSTV_ENABLE_DECODER && CSSTV_ENABLE_TXRX
csstv_status_t csstv_utils_stream_rx_to_decoder(
    csstv_txrx_t *rx,
    csstv_decoder_t *decoder,
    csstv_sample_t *buffer,
    size_t buffer_size
);
#endif /* CSSTV_ENABLE_DECODER && CSSTV_ENABLE_TXRX */

/*
 * ============================================================================
 * Complete Operation Helpers
 * ============================================================================
 */

/*
 * Complete transmit operation: encode image and transmit via TX.
 * 
 * This helper performs the complete transmit pipeline:
 * 1. Initialize encoder with mode and sample rate
 * 2. Set the image to transmit
 * 3. Initialize TX driver
 * 4. Start TX
 * 5. Stream encoder output to TX
 * 6. Cleanup
 * 
 * Parameters:
 *   mode: SSTV mode to use
 *   sample_rate: Audio sample rate
 *   image: Image to transmit
 *   txrx: TX/RX handle (must be initialized as TX)
 *   buffer: Buffer for intermediate sample storage
 *   buffer_size: Size of buffer in samples
 * 
 * Returns:
 *   CSSTV_OK on success
 *   CSSTV_ERROR_NULL if any parameter is NULL
 *   Other error codes from operations
 */
#if CSSTV_ENABLE_ENCODER && CSSTV_ENABLE_TXRX
csstv_status_t csstv_utils_transmit_image(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_txrx_t *txrx,
    csstv_sample_t *buffer,
    size_t buffer_size
);
#endif /* CSSTV_ENABLE_ENCODER && CSSTV_ENABLE_TXRX */

/*
 * Complete receive operation: receive via RX and decode image.
 * 
 * This helper performs the complete receive pipeline:
 * 1. Initialize decoder with mode and sample rate
 * 2. Set the output image buffer
 * 3. Initialize RX driver
 * 4. Start RX
 * 5. Stream RX input to decoder
 * 6. Cleanup
 * 
 * Parameters:
 *   mode: SSTV mode to use (or CSSTV_MODE_AUTO for auto-detection)
 *   sample_rate: Audio sample rate
 *   image: Output image buffer
 *   rx: TX/RX handle (must be initialized as RX)
 *   buffer: Buffer for intermediate sample storage
 *   buffer_size: Size of buffer in samples
 * 
 * Returns:
 *   CSSTV_OK on success
 *   CSSTV_ERROR_NULL if any parameter is NULL
 *   Other error codes from operations
 */
#if CSSTV_ENABLE_DECODER && CSSTV_ENABLE_TXRX
csstv_status_t csstv_utils_receive_image(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_txrx_t *rx,
    csstv_sample_t *buffer,
    size_t buffer_size
);
#endif /* CSSTV_ENABLE_DECODER && CSSTV_ENABLE_TXRX */

/*
 * ============================================================================
 * Buffer Management Helpers
 * ============================================================================
 */

/*
 * Calculate required buffer size for streaming operations.
 * 
 * Returns the recommended buffer size for encoder/decoder streaming
 * based on the SSTV mode. This ensures efficient buffering without
 * excessive memory usage.
 * 
 * Parameters:
 *   mode: SSTV mode
 * 
 * Returns:
 *   Recommended buffer size in samples
 */
size_t csstv_utils_calculate_buffer_size(csstv_mode_t mode);

/*
 * ============================================================================
 * Classic Radio Helpers
 * ============================================================================
 */

/*
 * Simple single-call transmit for classic radio projects.
 * 
 * This is the simplest API for transmitting an image. It handles
 * all initialization, streaming, and cleanup internally.
 * 
 * Note: This creates temporary encoder/decoder instances, so it's
 * less efficient than using the streaming helpers directly. Use this
 * for simple one-shot transmissions.
 * 
 * Parameters:
 *   mode: SSTV mode to use
 *   sample_rate: Audio sample rate
 *   image: Image to transmit
 *   tx_callback: Callback function for each chunk of audio samples
 *   callback_user_data: User data passed to callback
 * 
 * Returns:
 *   CSSTV_OK on success
 *   CSSTV_ERROR_NULL if image or callback is NULL
 *   Other error codes from operations
 */
#if CSSTV_ENABLE_ENCODER
typedef csstv_status_t (*csstv_tx_callback_t)(
    const csstv_sample_t *samples,
    size_t count,
    void *user_data
);

csstv_status_t csstv_utils_simple_transmit(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_tx_callback_t tx_callback,
    void *callback_user_data
);
#endif /* CSSTV_ENABLE_ENCODER */

/*
 * Simple single-call receive for classic radio projects.
 * 
 * This is the simplest API for receiving an image. It handles
 * all initialization, streaming, and cleanup internally.
 * 
 * Note: This creates temporary encoder/decoder instances, so it's
 * less efficient than using the streaming helpers directly. Use this
 * for simple one-shot receptions.
 * 
 * Parameters:
 *   mode: SSTV mode to use (or CSSTV_MODE_AUTO for auto-detection)
 *   sample_rate: Audio sample rate
 *   image: Output image buffer
 *   rx_callback: Callback function to request audio samples
 *   callback_user_data: User data passed to callback
 * 
 * Returns:
 *   CSSTV_OK on success
 *   CSSTV_ERROR_NULL if image or callback is NULL
 *   Other error codes from operations
 */
#if CSSTV_ENABLE_DECODER
typedef csstv_status_t (*csstv_rx_callback_t)(
    csstv_sample_t *samples,
    size_t capacity,
    size_t *consumed,
    void *user_data
);

csstv_status_t csstv_utils_simple_receive(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_rx_callback_t rx_callback,
    void *callback_user_data
);
#endif /* CSSTV_ENABLE_DECODER */

#ifdef __cplusplus
}
#endif

#endif /* CSSTV_UTILS_H */
