#include "csstv_txrx_driver.h"

#if defined(__riscv) && CSSTV_ENABLE_TXRX && \
    !defined(CH32V003) && !defined(CH32V00x) && !defined(__CH32V003__) && \
    !defined(CH32V203) && !defined(CH32V20x) && !defined(CH32V208) && \
    !defined(__CH32V20x__) && !defined(CH32V307) && !defined(CH32V30x) && \
    !defined(CH32V305) && !defined(__CH32V30x__)

#include <new>

namespace csstv {

/*
 * RISC-V PWM TX Driver Implementation
 *
 * Uses a platform-specific PWM peripheral for audio output. Peripheral
 * registers and GPIO muxing are vendor-specific, so this driver provides
 * the portable state machine and conversion contract while leaving the
 * hardware register setup as a platform integration point.
 */
class RiscvPwmTxDriver : public TxRxDriver
{
public:
    RiscvPwmTxDriver() : initialized_(false), running_(false), sample_rate_(0) {}
    ~RiscvPwmTxDriver() override = default;

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kTx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate == 0U)
        {
            return CSSTV_ERROR_INVALID_SAMPLE_RATE;
        }

        sample_rate_ = sample_rate;
        initialized_ = true;

        /* Configure the platform PWM peripheral, GPIO mux, clock divider,
         * and timer period for sample_rate_. The carrier frequency must be
         * high enough for the requested PCM sample rate and PWM resolution.
         */

        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        /* Enable the PWM channel and start the sample-rate timer. */
        running_ = true;

        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        /* Disable the PWM channel and sample-rate timer. */
        running_ = false;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        if (!initialized_ || !running_)
        {
            return CSSTV_ERROR_NOT_READY;
        }

        if (samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        /* Convert each signed 16-bit PCM sample to the platform PWM duty
         * range and queue it in the peripheral FIFO or DMA buffer.
         */
        *written = count;

        return CSSTV_OK;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        (void)samples;
        (void)capacity;
        if (consumed != nullptr)
        {
            *consumed = 0;
        }

        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        /* Return free space in the platform PWM/DMA queue. */
        return 512;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        /* Disable the PWM peripheral, restore GPIO mux, and gate its clock. */
        initialized_ = false;
    }

private:
    bool initialized_;
    bool running_;
    uint32_t sample_rate_;
};

TxRxDriver *create_pwm_tx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(RiscvPwmTxDriver))
    {
        return nullptr;
    }

    return new (driver_state) RiscvPwmTxDriver();
}

} /* namespace csstv */

#endif /* defined(__riscv) && CSSTV_ENABLE_TXRX */
