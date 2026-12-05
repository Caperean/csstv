#include "csstv_txrx_driver.h"

#if defined(__arm__) && CSSTV_ENABLE_TXRX

#include "arm_hal.h"

#include <new>
#include <string.h>

namespace csstv {

#if defined(CSSTV_ARM_PLATFORM_STM32)

/*
 * STM32 HAL I2S TX/RX Driver
 *
 * Uses an I2S_HandleTypeDef configured by STM32CubeMX/HAL. The public
 * config's handle field must point to that initialized handle; GPIO and
 * ESP-IDF DMA fields are ignored on this platform.
 */
class Stm32I2sTxRxDriver : public TxRxDriver
{
public:
    Stm32I2sTxRxDriver(const void *config, size_t config_size)
        : direction_(TxRxDirection::kTx),
          sample_rate_(0),
          buffer_size_(0),
          initialized_(false),
          running_(false),
          config_error_(false),
          hi2s_(nullptr)
    {
        if (config == nullptr)
        {
            csstv_txrx_i2s_config_init(&config_);
        }
        else if (config_size >= sizeof(config_))
        {
            memcpy(&config_, config, sizeof(config_));
        }
        else
        {
            csstv_txrx_i2s_config_init(&config_);
            config_error_ = true;
        }
    }

    ~Stm32I2sTxRxDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        if (config_error_)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        if (direction != TxRxDirection::kTx && direction != TxRxDirection::kRx)
        {
            return CSSTV_ERROR_UNSUPPORTED_MODE;
        }

        if (sample_rate == 0U)
        {
            return CSSTV_ERROR_INVALID_SAMPLE_RATE;
        }

        if (config_.handle == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        hi2s_ = static_cast<I2S_HandleTypeDef *>(config_.handle);
        if (hi2s_->State != HAL_I2S_STATE_READY)
        {
            hi2s_ = nullptr;
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        direction_ = direction;
        sample_rate_ = sample_rate;
        buffer_size_ = buffer_size;
        initialized_ = true;

        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        running_ = true;
        return CSSTV_OK;
    }

    csstv_status_t stop() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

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

        if (direction_ != TxRxDirection::kTx || samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        *written = 0;
        const uint32_t timeout_ms = config_.timeout_ms != 0U ? config_.timeout_ms : 1000U;

        while (*written < count)
        {
            const size_t remaining = count - *written;
            const uint16_t chunk = static_cast<uint16_t>(remaining > 1024U ? 1024U : remaining);
            const HAL_StatusTypeDef status = HAL_I2S_Transmit(
                hi2s_,
                reinterpret_cast<uint16_t *>(const_cast<csstv_sample_t *>(samples + *written)),
                chunk,
                timeout_ms);

            if (status != HAL_OK)
            {
                return (*written != 0U) ? CSSTV_OK : CSSTV_ERROR_NOT_READY;
            }

            *written += chunk;
        }

        return CSSTV_OK;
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

        if (direction_ != TxRxDirection::kRx || samples == nullptr || consumed == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        *consumed = 0;
        const uint32_t timeout_ms = config_.timeout_ms != 0U ? config_.timeout_ms : 1000U;

        while (*consumed < capacity)
        {
            const size_t remaining = capacity - *consumed;
            const uint16_t chunk = static_cast<uint16_t>(remaining > 1024U ? 1024U : remaining);
            const HAL_StatusTypeDef status = HAL_I2S_Receive(
                hi2s_,
                reinterpret_cast<uint16_t *>(samples + *consumed),
                chunk,
                timeout_ms);

            if (status != HAL_OK)
            {
                return (*consumed != 0U) ? CSSTV_OK : CSSTV_ERROR_NOT_READY;
            }

            *consumed += chunk;
        }

        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        return buffer_size_;
    }

    void deinit() override
    {
        /* The I2S_HandleTypeDef is owned and deinitialized by the application. */
        initialized_ = false;
        running_ = false;
    }

private:
    TxRxDirection direction_;
    uint32_t sample_rate_;
    uint32_t buffer_size_;
    bool initialized_;
    bool running_;
    bool config_error_;
    I2S_HandleTypeDef *hi2s_;
    csstv_txrx_i2s_config_t config_;
};

#endif /* CSSTV_ARM_PLATFORM_STM32 */

TxRxDriver *create_i2s_txrx_driver(
    void *driver_state,
    size_t driver_state_size,
    const void *config,
    size_t config_size)
{
#if defined(CSSTV_ARM_PLATFORM_STM32)
    if (driver_state != nullptr && driver_state_size >= sizeof(Stm32I2sTxRxDriver))
    {
        return new (driver_state) Stm32I2sTxRxDriver(config, config_size);
    }
#else
    (void)driver_state;
    (void)driver_state_size;
    (void)config;
    (void)config_size;
#endif

    return nullptr;
}

} /* namespace csstv */

#endif /* defined(__arm__) && CSSTV_ENABLE_TXRX */
