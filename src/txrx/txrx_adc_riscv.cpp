#include "csstv_txrx_driver.h"

#if defined(__riscv) && CSSTV_ENABLE_TXRX && \
    !defined(CH32V003) && !defined(CH32V00x) && !defined(__CH32V003__) && \
    !defined(CH32V203) && !defined(CH32V20x) && !defined(CH32V208) && \
    !defined(__CH32V20x__) && !defined(CH32V307) && !defined(CH32V30x) && \
    !defined(CH32V305) && !defined(__CH32V30x__)

#include <new>

namespace csstv {

/*
 * RISC-V ADC RX Driver Implementation
 *
 * Uses a platform-specific ADC peripheral for audio input. Peripheral
 * registers, trigger sources, and GPIO analog muxing are vendor-specific,
 * so this driver provides the portable state machine and conversion
 * contract while leaving hardware setup as a platform integration point.
 */
class RiscvAdcRxDriver : public TxRxDriver
{
public:
    RiscvAdcRxDriver() : initialized_(false), running_(false), sample_rate_(0) {}
    ~RiscvAdcRxDriver() override = default;

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (direction != TxRxDirection::kRx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate == 0U)
        {
            return CSSTV_ERROR_INVALID_SAMPLE_RATE;
        }

        sample_rate_ = sample_rate;
        initialized_ = true;

        /* Configure the platform ADC peripheral, analog GPIO mux, sample
         * rate divider, and conversion-complete interrupt or DMA channel.
         */

        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        /* Enable continuous ADC conversion and the sample delivery path. */
        running_ = true;

        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        /* Disable ADC conversions and the sample delivery path. */
        running_ = false;

        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        (void)samples;
        (void)count;
        if (written != nullptr)
        {
            *written = 0;
        }

        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        if (!initialized_ || !running_)
        {
            return CSSTV_ERROR_NOT_READY;
        }

        if (samples == nullptr || consumed == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        /* Read captured ADC codes, remove mid-rail DC bias, scale them to
         * signed 16-bit PCM, and copy up to capacity samples.
         */
        *consumed = 0;

        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        /* Return samples currently queued by the ADC/DMA path. */
        return 0;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        /* Disable the ADC peripheral, restore GPIO analog mux, and gate
         * its clock.
         */
        initialized_ = false;
    }

private:
    bool initialized_;
    bool running_;
    uint32_t sample_rate_;
};

TxRxDriver *create_adc_rx_driver(void *driver_state, size_t driver_state_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(RiscvAdcRxDriver))
    {
        return nullptr;
    }

    return new (driver_state) RiscvAdcRxDriver();
}

} /* namespace csstv */

#endif /* defined(__riscv) && CSSTV_ENABLE_TXRX */
