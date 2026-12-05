#include "csstv_txrx_driver.h"

#if defined(__arm__) && CSSTV_ENABLE_TXRX

#include "arm_hal.h"

#if defined(CSSTV_ARM_PLATFORM_NRF5X)

#include <nrfx_i2s.h>
#include <new>
#include <string.h>

namespace csstv {

/*
 * nRF52840 / nRF5340 I2S Driver (nrfx)
 *
 * Uses the nRF52 I2S peripheral with EasyDMA. Each 32-bit word carries one
 * channel slot; for 16-bit samples the data is left-justified in the upper
 * 16 bits (NRF_I2S_ALIGN_LEFT). Stereo frames are two words (L then R);
 * mono is duplicated on TX and the left slot is used on RX.
 *
 * Pins come from csstv_txrx_i2s_config_t:
 *   bclk_gpio -> sck, ws_gpio -> lrck, mclk_gpio -> mck,
 *   dout_gpio -> sdout, din_gpio -> sdin.
 * Defaults: SCK=4, LRCK=5, MCK=not connected, SDOUT=6, SDIN=7 (P0 pins).
 *
 * Only one I2S instance is supported.
 */

static constexpr uint32_t kNrfI2sDmaWords = 256;   /* 32-bit words per buffer */
static constexpr size_t   kNrfI2sRingSize = 64;    /* samples */
static constexpr size_t   kNrfI2sRingMask = kNrfI2sRingSize - 1;

/* EasyDMA buffers must reside in SRAM; keep them static. */
static uint32_t g_nrf_i2s_tx_buffer[kNrfI2sDmaWords];
static uint32_t g_nrf_i2s_rx_buffer[kNrfI2sDmaWords];

class Nrf52I2sDriver;
static Nrf52I2sDriver *g_active_nrf_i2s = nullptr;

class Nrf52I2sDriver : public TxRxDriver
{
public:
    Nrf52I2sDriver()
        : initialized_(false),
          running_(false),
          direction_(TxRxDirection::kTx),
          sample_rate_(16000),
          sck_pin_(4),
          lrck_pin_(5),
          mck_pin_(NRF_I2S_PIN_NOT_CONNECTED),
          sdout_pin_(6),
          sdin_pin_(7),
          head_(0),
          tail_(0),
          overruns_(0)
    {
        i2s_inst_ = NRFX_I2S_INSTANCE(NRF_I2S);
    }

    ~Nrf52I2sDriver() override
    {
        deinit();
    }

    void set_pins(int bclk, int ws, int mclk, int dout, int din)
    {
        /* nRF52 I2S pin numbers are 0..31 (P0). Values < 0 keep defaults. */
        if (bclk >= 0 && bclk <= 31) sck_pin_   = static_cast<uint32_t>(bclk);
        if (ws   >= 0 && ws   <= 31) lrck_pin_  = static_cast<uint32_t>(ws);
        if (mclk >= 0 && mclk <= 31) mck_pin_   = static_cast<uint32_t>(mclk);
        if (dout >= 0 && dout <= 31) sdout_pin_ = static_cast<uint32_t>(dout);
        if (din  >= 0 && din  <= 31) sdin_pin_  = static_cast<uint32_t>(din);
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (sample_rate == 0U)
        {
            return CSSTV_ERROR_INVALID_SAMPLE_RATE;
        }
        if (g_active_nrf_i2s != nullptr && g_active_nrf_i2s != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        direction_ = direction;
        sample_rate_ = sample_rate;
        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        nrfx_i2s_config_t cfg = NRFX_I2S_DEFAULT_CONFIG(
            static_cast<uint32_t>(sck_pin_),
            static_cast<uint32_t>(lrck_pin_),
            static_cast<uint32_t>(mck_pin_),
            (direction == TxRxDirection::kTx)
                ? static_cast<uint32_t>(sdout_pin_) : NRF_I2S_PIN_NOT_CONNECTED,
            (direction == TxRxDirection::kRx)
                ? static_cast<uint32_t>(sdin_pin_)  : NRF_I2S_PIN_NOT_CONNECTED);

        cfg.channels = NRF_I2S_CHANNELS_STEREO;

        nrfx_i2s_clk_params_t clk_params;
        clk_params.base_clock_freq = 32000000U; /* PCLK32M */
        clk_params.transfer_rate   = sample_rate;
        clk_params.swidth          = NRF_I2S_SWIDTH_16BIT;
        clk_params.allow_bypass    = false;
        if (nrfx_i2s_prescalers_calc(&clk_params, &cfg.prescalers) != 0)
        {
            return CSSTV_ERROR_INVALID_SAMPLE_RATE;
        }

        if (nrfx_i2s_init(&i2s_inst_, &cfg, i2s_data_handler) != 0)
        {
            return CSSTV_ERROR_BUSY;
        }

        g_active_nrf_i2s = this;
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

        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        uint32_t *buf = (direction_ == TxRxDirection::kTx)
            ? g_nrf_i2s_tx_buffer : g_nrf_i2s_rx_buffer;
        if (direction_ == TxRxDirection::kTx)
        {
            fill_tx_buffer(buf);
        }
        else
        {
            memset(buf, 0, sizeof(g_nrf_i2s_rx_buffer));
        }

        nrfx_i2s_buffers_t buffers;
        buffers.p_rx_buffer = (direction_ == TxRxDirection::kRx) ? buf : nullptr;
        buffers.p_tx_buffer = (direction_ == TxRxDirection::kTx) ? buf : nullptr;
        buffers.buffer_size = kNrfI2sDmaWords;

        if (nrfx_i2s_start(&i2s_inst_, &buffers, 0) != 0)
        {
            return CSSTV_ERROR_NOT_READY;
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

        nrfx_i2s_stop(&i2s_inst_);
        running_ = false;
        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        if (!initialized_ || direction_ != TxRxDirection::kTx)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        size_t pushed = 0;
        uint8_t head = head_;
        while (pushed < count)
        {
            uint8_t next = (head + 1) & kNrfI2sRingMask;
            if (next == tail_)
            {
                break;
            }
            ring_[head] = samples[pushed++];
            head = next;
        }
        head_ = head;
        *written = pushed;
        return CSSTV_OK;
    }

    csstv_status_t read(
        csstv_sample_t *samples,
        size_t capacity,
        size_t *consumed) override
    {
        if (!initialized_ || !running_ || direction_ != TxRxDirection::kRx)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || consumed == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        size_t count = 0;
        uint8_t tail = tail_;
        while (count < capacity && tail != head_)
        {
            samples[count++] = ring_[tail];
            tail = (tail + 1) & kNrfI2sRingMask;
        }
        tail_ = tail;
        *consumed = count;
        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        uint8_t head = head_;
        uint8_t tail = tail_;
        if (direction_ == TxRxDirection::kTx)
        {
            size_t used = (head - tail) & kNrfI2sRingMask;
            return (kNrfI2sRingSize - 1) - used;
        }
        return (head - tail) & kNrfI2sRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }
        if (initialized_)
        {
            nrfx_i2s_uninit(&i2s_inst_);
            if (g_active_nrf_i2s == this)
            {
                g_active_nrf_i2s = nullptr;
            }
            initialized_ = false;
        }
    }

    /* Entry point for I2S_IRQHandler (defined below) */
    void irq_handler_entry()
    {
        nrfx_i2s_irq_handler(&i2s_inst_);
    }

    /* nrfx data handler (called from I2S IRQ context) */
    void on_i2s_event(nrfx_i2s_buffers_t const *p_released, uint32_t status)
    {
        if (p_released != nullptr)
        {
            if (direction_ == TxRxDirection::kTx && p_released->p_tx_buffer != nullptr)
            {
                fill_tx_buffer(const_cast<uint32_t *>(p_released->p_tx_buffer));
            }
            else if (direction_ == TxRxDirection::kRx && p_released->p_rx_buffer != nullptr)
            {
                drain_rx_buffer(const_cast<uint32_t *>(p_released->p_rx_buffer));
            }
        }

        if (status & NRFX_I2S_STATUS_NEXT_BUFFERS_NEEDED)
        {
            nrfx_i2s_buffers_t next;
            next.p_rx_buffer = (direction_ == TxRxDirection::kRx)
                ? g_nrf_i2s_rx_buffer : nullptr;
            next.p_tx_buffer = (direction_ == TxRxDirection::kTx)
                ? g_nrf_i2s_tx_buffer : nullptr;
            next.buffer_size = kNrfI2sDmaWords;
            nrfx_i2s_next_buffers_set(&i2s_inst_, &next);
        }
        else if (status & NRFX_I2S_STATUS_TRANSFER_STOPPED)
        {
            running_ = false;
        }
    }

private:
    static void i2s_data_handler(nrfx_i2s_buffers_t const *p_released, uint32_t status)
    {
        if (g_active_nrf_i2s != nullptr)
        {
            g_active_nrf_i2s->on_i2s_event(p_released, status);
        }
    }

    static uint32_t pack_sample(csstv_sample_t s)
    {
        /* 16-bit left-justified in a 32-bit word */
        return (static_cast<uint32_t>(static_cast<uint16_t>(s))) << 16;
    }

    void fill_tx_buffer(uint32_t *dst)
    {
        /* 256 words = 128 stereo frames; each sample duplicated to L/R */
        for (size_t i = 0; i < kNrfI2sDmaWords; i += 2)
        {
            uint8_t tail = tail_;
            uint32_t word;
            if (tail != head_)
            {
                word = pack_sample(ring_[tail]);
                tail_ = (tail + 1) & kNrfI2sRingMask;
            }
            else
            {
                word = 0;
                overruns_++;
            }
            dst[i]     = word; /* left slot */
            dst[i + 1] = word; /* right slot */
        }
    }

    void drain_rx_buffer(uint32_t *src)
    {
        /* 256 words = 128 stereo frames; take the left slot of each frame */
        for (size_t i = 0; i < kNrfI2sDmaWords; i += 2)
        {
            int16_t sample = static_cast<int16_t>(src[i] >> 16);
            uint8_t next = (head_ + 1) & kNrfI2sRingMask;
            if (next != tail_)
            {
                ring_[head_] = sample;
                head_ = next;
            }
            else
            {
                overruns_++;
            }
        }
    }

    nrfx_i2s_t i2s_inst_;
    bool initialized_;
    bool running_;
    TxRxDirection direction_;
    uint32_t sample_rate_;
    uint32_t sck_pin_;
    uint32_t lrck_pin_;
    uint32_t mck_pin_;
    uint32_t sdout_pin_;
    uint32_t sdin_pin_;

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_[kNrfI2sRingSize];
};

extern "C" void I2S_IRQHandler(void)
{
    /* nRF52840 / nRF5340 have a single I2S peripheral */
    if (csstv::g_active_nrf_i2s != nullptr)
    {
        csstv::g_active_nrf_i2s->irq_handler_entry();
    }
}

TxRxDriver *create_i2s_txrx_driver(
    void *driver_state,
    size_t driver_state_size,
    const void *config,
    size_t config_size)
{
    if (driver_state == nullptr ||
        driver_state_size < sizeof(Nrf52I2sDriver))
    {
        return nullptr;
    }

    Nrf52I2sDriver *driver = new (driver_state) Nrf52I2sDriver();

    if (config != nullptr &&
        config_size >= sizeof(csstv_txrx_i2s_config_t))
    {
        const csstv_txrx_i2s_config_t *i2s =
            static_cast<const csstv_txrx_i2s_config_t *>(config);
        driver->set_pins(
            i2s->bclk_gpio,
            i2s->ws_gpio,
            i2s->mclk_gpio,
            i2s->dout_gpio,
            i2s->din_gpio);
    }

    return driver;
}

} /* namespace csstv */

#endif /* CSSTV_ARM_PLATFORM_NRF5X */
#endif /* defined(__arm__) && CSSTV_ENABLE_TXRX */
