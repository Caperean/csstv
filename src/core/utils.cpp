#include "csstv_utils.h"

#include "csstv_internal.h"

#include <string.h>

namespace csstv {

/* Internal encoder state helper */
EncoderState *encoder_state(csstv_encoder_t *encoder)
{
    return reinterpret_cast<EncoderState *>(encoder->storage);
}

const EncoderState *encoder_state(const csstv_encoder_t *encoder)
{
    return reinterpret_cast<const EncoderState *>(encoder->storage);
}

/* Internal decoder state helper */
DecoderState *decoder_state(csstv_decoder_t *decoder)
{
    return reinterpret_cast<DecoderState *>(decoder->storage);
}

const DecoderState *decoder_state(const csstv_decoder_t *decoder)
{
    return reinterpret_cast<const DecoderState *>(decoder->storage);
}

} /* namespace csstv */

extern "C" {

csstv_status_t csstv_utils_stream_encoder_to_tx(
    csstv_encoder_t *encoder,
    csstv_txrx_t *txrx,
    csstv_sample_t *buffer,
    size_t buffer_size)
{
    if (encoder == NULL || txrx == NULL || buffer == NULL)
    {
        return CSSTV_ERROR_NULL;
    }

    if (buffer_size == 0)
    {
        return CSSTV_ERROR_INVALID_IMAGE;
    }

    /* Stream encoder output to TX until finished */
    while (!csstv_encoder_finished(encoder))
    {
        size_t read_count = 0;
        const csstv_status_t read_status = csstv_encoder_read(
            encoder,
            buffer,
            buffer_size,
            &read_count);

        if (read_status != CSSTV_OK)
        {
            return read_status;
        }

        if (read_count == 0)
        {
            break;
        }

        size_t written_count = 0;
        const csstv_status_t write_status = csstv_txrx_write(
            txrx,
            buffer,
            read_count,
            &written_count);

        if (write_status != CSSTV_OK)
        {
            return write_status;
        }

        if (written_count < read_count)
        {
            /* TX buffer full, retry */
            continue;
        }
    }

    return CSSTV_OK;
}

csstv_status_t csstv_utils_stream_rx_to_decoder(
    csstv_txrx_t *rx,
    csstv_decoder_t *decoder,
    csstv_sample_t *buffer,
    size_t buffer_size)
{
    if (rx == NULL || decoder == NULL || buffer == NULL)
    {
        return CSSTV_ERROR_NULL;
    }

    if (buffer_size == 0)
    {
        return CSSTV_ERROR_INVALID_IMAGE;
    }

    /* Stream RX input to decoder until finished */
    while (!csstv_decoder_finished(decoder))
    {
        size_t read_count = 0;
        const csstv_status_t read_status = csstv_txrx_read(
            rx,
            buffer,
            buffer_size,
            &read_count);

        if (read_status != CSSTV_OK)
        {
            return read_status;
        }

        if (read_count == 0)
        {
            /* No data available, wait */
            continue;
        }

        size_t written_count = 0;
        const csstv_status_t write_status = csstv_decoder_write(
            decoder,
            buffer,
            read_count,
            &written_count);

        if (write_status != CSSTV_OK)
        {
            return write_status;
        }
    }

    return CSSTV_OK;
}

csstv_status_t csstv_utils_transmit_image(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_txrx_t *txrx,
    csstv_sample_t *buffer,
    size_t buffer_size)
{
    if (image == NULL || txrx == NULL || buffer == NULL)
    {
        return CSSTV_ERROR_NULL;
    }

    /* Initialize encoder */
    csstv_encoder_t encoder;
    csstv_status_t status = csstv_encoder_init(&encoder, mode, sample_rate);
    if (status != CSSTV_OK)
    {
        return status;
    }

    /* Set image */
    status = csstv_encoder_set_image(&encoder, image);
    if (status != CSSTV_OK)
    {
        csstv_encoder_deinit(&encoder);
        return status;
    }

    /* Start TX */
    status = csstv_txrx_start(txrx);
    if (status != CSSTV_OK)
    {
        csstv_encoder_deinit(&encoder);
        return status;
    }

    /* Stream encoder to TX */
    status = csstv_utils_stream_encoder_to_tx(&encoder, txrx, buffer, buffer_size);

    /* Stop TX */
    csstv_txrx_stop(txrx);

    /* Cleanup encoder */
    csstv_encoder_deinit(&encoder);

    return status;
}

csstv_status_t csstv_utils_receive_image(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_txrx_t *rx,
    csstv_sample_t *buffer,
    size_t buffer_size)
{
    if (image == NULL || rx == NULL || buffer == NULL)
    {
        return CSSTV_ERROR_NULL;
    }

    /* Initialize decoder */
    csstv_decoder_t decoder;
    csstv_status_t status = csstv_decoder_init(&decoder, mode, sample_rate);
    if (status != CSSTV_OK)
    {
        return status;
    }

    /* Set output image */
    status = csstv_decoder_set_image(&decoder, image);
    if (status != CSSTV_OK)
    {
        csstv_decoder_deinit(&decoder);
        return status;
    }

    /* Start RX */
    status = csstv_txrx_start(rx);
    if (status != CSSTV_OK)
    {
        csstv_decoder_deinit(&decoder);
        return status;
    }

    /* Stream RX to decoder */
    status = csstv_utils_stream_rx_to_decoder(rx, &decoder, buffer, buffer_size);

    /* Stop RX */
    csstv_txrx_stop(rx);

    /* Cleanup decoder */
    csstv_decoder_deinit(&decoder);

    return status;
}

size_t csstv_utils_calculate_buffer_size(csstv_mode_t mode)
{
    /* Calculate recommended buffer size based on mode */
    /* Use enough for ~10ms of audio at typical sample rates */
    
    csstv_mode_info_t info;
    if (csstv_mode_get_info(mode, &info) != CSSTV_OK)
    {
        return 512;  /* Default fallback */
    }

    /* Approximate buffer size based on mode duration */
    /* For longer modes, use larger buffers */
    const uint32_t duration_ms = info.duration_ms;
    
    if (duration_ms < 60000)
    {
        return 512;   /* ~10ms at 48kHz */
    }
    else if (duration_ms < 120000)
    {
        return 1024;  /* ~20ms at 48kHz */
    }
    else if (duration_ms < 180000)
    {
        return 2048;  /* ~40ms at 48kHz */
    }
    else
    {
        return 4096;  /* ~80ms at 48kHz */
    }
}

csstv_status_t csstv_utils_simple_transmit(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_tx_callback_t tx_callback,
    void *callback_user_data)
{
    if (image == NULL || tx_callback == NULL)
    {
        return CSSTV_ERROR_NULL;
    }

    /* Initialize encoder */
    csstv_encoder_t encoder;
    csstv_status_t status = csstv_encoder_init(&encoder, mode, sample_rate);
    if (status != CSSTV_OK)
    {
        return status;
    }

    /* Set image */
    status = csstv_encoder_set_image(&encoder, image);
    if (status != CSSTV_OK)
    {
        csstv_encoder_deinit(&encoder);
        return status;
    }

    /* Note: For heap-free operation, user must provide buffer via callback
     * This simple function uses a stack buffer for small chunks */
    const size_t buffer_size = 256;  /* Small chunk for stack allocation */
    csstv_sample_t buffer[256];

    /* Stream encoder output via callback */
    while (!csstv_encoder_finished(&encoder))
    {
        size_t read_count = 0;
        status = csstv_encoder_read(&encoder, buffer, buffer_size, &read_count);
        if (status != CSSTV_OK)
        {
            csstv_encoder_deinit(&encoder);
            return status;
        }

        if (read_count == 0)
        {
            break;
        }

        /* Call user callback */
        status = tx_callback(buffer, read_count, callback_user_data);
        if (status != CSSTV_OK)
        {
            csstv_encoder_deinit(&encoder);
            return status;
        }
    }

    /* Cleanup */
    csstv_encoder_deinit(&encoder);

    return CSSTV_OK;
}

csstv_status_t csstv_utils_simple_receive(
    csstv_mode_t mode,
    uint32_t sample_rate,
    const csstv_image_t *image,
    csstv_rx_callback_t rx_callback,
    void *callback_user_data)
{
    if (image == NULL || rx_callback == NULL)
    {
        return CSSTV_ERROR_NULL;
    }

    /* Initialize decoder */
    csstv_decoder_t decoder;
    csstv_status_t status = csstv_decoder_init(&decoder, mode, sample_rate);
    if (status != CSSTV_OK)
    {
        return status;
    }

    /* Set output image */
    status = csstv_decoder_set_image(&decoder, image);
    if (status != CSSTV_OK)
    {
        csstv_decoder_deinit(&decoder);
        return status;
    }

    /* Note: For heap-free operation, user must provide buffer via callback
     * This simple function uses a stack buffer for small chunks */
    const size_t buffer_size = 256;  /* Small chunk for stack allocation */
    csstv_sample_t buffer[256];

    /* Stream RX input via callback to decoder */
    while (!csstv_decoder_finished(&decoder))
    {
        /* Call user callback to get samples */
        size_t consumed = 0;
        status = rx_callback(buffer, buffer_size, &consumed, callback_user_data);
        if (status != CSSTV_OK)
        {
            csstv_decoder_deinit(&decoder);
            return status;
        }

        if (consumed == 0)
        {
            /* No data available, retry */
            continue;
        }

        /* Write to decoder */
        size_t written = 0;
        status = csstv_decoder_write(&decoder, buffer, consumed, &written);
        if (status != CSSTV_OK)
        {
            csstv_decoder_deinit(&decoder);
            return status;
        }
    }

    /* Cleanup */
    csstv_decoder_deinit(&decoder);

    return CSSTV_OK;
}

} /* extern "C" */
