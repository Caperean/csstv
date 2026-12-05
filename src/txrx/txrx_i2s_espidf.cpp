#include "csstv_txrx_driver.h"

#if CSSTV_ENABLE_TXRX && defined(ESP_PLATFORM) && \
    (defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32S2) || \
     defined(CONFIG_IDF_TARGET_ESP32S3) || defined(CONFIG_IDF_TARGET_ESP32C3) || \
     defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32H2))

#include "driver/i2s_std.h"

#include <new>
#include <string.h>

namespace csstv {

/*
 * ESP32 I2S TX/RX Driver
 *
 * Uses the ESP-IDF standard-mode I2S driver. The public configuration
 * supplies GPIO pins, optional MCLK, inversion flags, DMA sizing, and the
 * blocking timeout used by read()/write(). When no configuration is supplied,
 * common dev-board pinouts are selected per target.
 */
class Esp32I2sTxRxDriver : public TxRxDriver
{
public:
    Esp32I2sTxRxDriver(const void *config, size_t config_size)
        : direction_(TxRxDirection::kTx),
          sample_rate_(0),
          initialized_(false),
          running_(false),
          config_error_(false),
          channel_(nullptr),
          dma_capacity_(0)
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

    ~Esp32I2sTxRxDriver() override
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

        (void)buffer_size;
        direction_ = direction;
        sample_rate_ = sample_rate;

        const int32_t default_bclk = default_bclk_gpio();
        const int32_t default_ws = default_ws_gpio();
        const int32_t default_dout = default_dout_gpio();
        const int32_t default_din = default_din_gpio();

        const int32_t resolved_bclk = resolve_gpio(config_.bclk_gpio, default_bclk);
        const int32_t resolved_ws = resolve_gpio(config_.ws_gpio, default_ws);
        const int32_t resolved_mclk = resolve_gpio(config_.mclk_gpio, CSSTV_TXRX_GPIO_UNUSED);

        int32_t resolved_dout = config_.dout_gpio;
        if (resolved_dout == CSSTV_TXRX_GPIO_DEFAULT)
        {
            resolved_dout = (direction_ == TxRxDirection::kTx)
                ? default_dout
                : CSSTV_TXRX_GPIO_UNUSED;
        }

        int32_t resolved_din = config_.din_gpio;
        if (resolved_din == CSSTV_TXRX_GPIO_DEFAULT)
        {
            resolved_din = (direction_ == TxRxDirection::kRx)
                ? default_din
                : CSSTV_TXRX_GPIO_UNUSED;
        }

        if (!valid_gpio(resolved_bclk) || !valid_gpio(resolved_ws) ||
            !valid_gpio(resolved_dout) || !valid_gpio(resolved_din) ||
            !valid_gpio(resolved_mclk) ||
            resolved_bclk == CSSTV_TXRX_GPIO_UNUSED ||
            resolved_ws == CSSTV_TXRX_GPIO_UNUSED ||
            (direction_ == TxRxDirection::kTx && resolved_dout == CSSTV_TXRX_GPIO_UNUSED) ||
            (direction_ == TxRxDirection::kRx && resolved_din == CSSTV_TXRX_GPIO_UNUSED))
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
        if (config_.dma_desc_num != 0U)
        {
            chan_cfg.dma_desc_num = config_.dma_desc_num;
        }
        if (config_.dma_frame_num != 0U)
        {
            chan_cfg.dma_frame_num = config_.dma_frame_num;
        }

        dma_capacity_ = static_cast<size_t>(chan_cfg.dma_desc_num) * chan_cfg.dma_frame_num;

        esp_err_t err = (direction_ == TxRxDirection::kTx)
            ? i2s_new_channel(&chan_cfg, &channel_, nullptr)
            : i2s_new_channel(&chan_cfg, nullptr, &channel_);
        if (err != ESP_OK)
        {
            channel_ = nullptr;
            return CSSTV_ERROR;
        }

        const i2s_std_config_t std_cfg = {
            I2S_STD_CLK_DEFAULT_CONFIG(sample_rate_),
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
            {
                to_gpio_num(resolved_mclk),
                to_gpio_num(resolved_bclk),
                to_gpio_num(resolved_ws),
                to_gpio_num(resolved_dout),
                to_gpio_num(resolved_din),
                {
                    static_cast<uint32_t>(config_.invert_mclk),
                    static_cast<uint32_t>(config_.invert_bclk),
                    static_cast<uint32_t>(config_.invert_ws),
                },
            },
        };

        err = i2s_channel_init_std_mode(channel_, &std_cfg);
        if (err != ESP_OK)
        {
            i2s_del_channel(channel_);
            channel_ = nullptr;
            return CSSTV_ERROR;
        }

        initialized_ = true;
        return CSSTV_OK;
    }

    csstv_status_t start() override
    {
        if (!initialized_)
        {
            return CSSTV_ERROR_NOT_INITIALIZED;
        }

        if (running_)
        {
            return CSSTV_OK;
        }

        if (i2s_channel_enable(channel_) != ESP_OK)
        {
            return CSSTV_ERROR;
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

        if (!running_)
        {
            return CSSTV_OK;
        }

        if (i2s_channel_disable(channel_) != ESP_OK)
        {
            return CSSTV_ERROR;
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

        size_t bytes_written = 0;
        const size_t bytes = count * sizeof(csstv_sample_t);
        const uint32_t timeout_ms = config_.timeout_ms != 0U ? config_.timeout_ms : 1000U;
        const esp_err_t err = i2s_channel_write(
            channel_,
            samples,
            bytes,
            &bytes_written,
            timeout_ms);

        *written = bytes_written / sizeof(csstv_sample_t);

        if (err == ESP_OK)
        {
            return CSSTV_OK;
        }

        return (*written != 0U) ? CSSTV_OK : CSSTV_ERROR_NOT_READY;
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

        size_t bytes_read = 0;
        const size_t bytes = capacity * sizeof(csstv_sample_t);
        const uint32_t timeout_ms = config_.timeout_ms != 0U ? config_.timeout_ms : 1000U;
        const esp_err_t err = i2s_channel_read(
            channel_,
            samples,
            bytes,
            &bytes_read,
            timeout_ms);

        *consumed = bytes_read / sizeof(csstv_sample_t);

        if (err == ESP_OK)
        {
            return CSSTV_OK;
        }

        return (*consumed != 0U) ? CSSTV_OK : CSSTV_ERROR_NOT_READY;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        return dma_capacity_;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (channel_ != nullptr)
        {
            i2s_del_channel(channel_);
            channel_ = nullptr;
        }

        initialized_ = false;
        running_ = false;
    }

private:
    static int32_t resolve_gpio(int32_t configured, int32_t fallback)
    {
        return configured == CSSTV_TXRX_GPIO_DEFAULT ? fallback : configured;
    }

    static bool valid_gpio(int32_t gpio)
    {
        return gpio >= CSSTV_TXRX_GPIO_UNUSED;
    }

    static gpio_num_t to_gpio_num(int32_t gpio)
    {
        return gpio == CSSTV_TXRX_GPIO_UNUSED
            ? I2S_GPIO_UNUSED
            : static_cast<gpio_num_t>(gpio);
    }

#if defined(CONFIG_IDF_TARGET_ESP32)
    /* ESP32-DevKitC common I2S pins */
    static int32_t default_bclk_gpio() { return 26; }
    static int32_t default_ws_gpio() { return 25; }
    static int32_t default_dout_gpio() { return 27; }
    static int32_t default_din_gpio() { return 34; }
#elif defined(CONFIG_IDF_TARGET_ESP32S2)
    /* ESP32-S2-DevKitM common I2S pins */
    static int32_t default_bclk_gpio() { return 13; }
    static int32_t default_ws_gpio() { return 14; }
    static int32_t default_dout_gpio() { return 15; }
    static int32_t default_din_gpio() { return 12; }
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
    /* ESP32-S3-DevKitC-1 common I2S pins */
    static int32_t default_bclk_gpio() { return 12; }
    static int32_t default_ws_gpio() { return 13; }
    static int32_t default_dout_gpio() { return 14; }
    static int32_t default_din_gpio() { return 15; }
#elif defined(CONFIG_IDF_TARGET_ESP32H2)
    /* ESP32-H2-DevKitM common I2S pins */
    static int32_t default_bclk_gpio() { return 8; }
    static int32_t default_ws_gpio() { return 9; }
    static int32_t default_dout_gpio() { return 10; }
    static int32_t default_din_gpio() { return 11; }
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
    static int32_t default_bclk_gpio() { return 4; }
    static int32_t default_ws_gpio() { return 5; }
    static int32_t default_dout_gpio() { return 6; }
    static int32_t default_din_gpio() { return 7; }
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
    static int32_t default_bclk_gpio() { return 10; }
    static int32_t default_ws_gpio() { return 11; }
    static int32_t default_dout_gpio() { return 23; }
    static int32_t default_din_gpio() { return 4; }
#endif

    TxRxDirection direction_;
    uint32_t sample_rate_;
    bool initialized_;
    bool running_;
    bool config_error_;
    i2s_chan_handle_t channel_;
    size_t dma_capacity_;
    csstv_txrx_i2s_config_t config_;
};

TxRxDriver *create_i2s_txrx_driver(
    void *driver_state,
    size_t driver_state_size,
    const void *config,
    size_t config_size)
{
    if (driver_state == nullptr || driver_state_size < sizeof(Esp32I2sTxRxDriver))
    {
        return nullptr;
    }

    return new (driver_state) Esp32I2sTxRxDriver(config, config_size);
}

} /* namespace csstv */

#endif /* ESP32 ESP-IDF I2S */
