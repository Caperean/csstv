#include "csstv_txrx_driver.h"

#if defined(__arm__) && CSSTV_ENABLE_TXRX

#include "arm_hal.h"

#if defined(CSSTV_ARM_PLATFORM_RP2XXX)

#include "hardware/pio.h"
#include "hardware/gpio.h"
#include <new>
#include <string.h>

namespace csstv {

/*
 * RP2040 / RP2350 PIO I2S Driver
 *
 * PIO state machine + two chained DMA channels stream audio, adapted from
 * the MicroPython rp2 machine_i2s implementation (MIT, Mike Teachman).
 *
 * - TX: 16-bit mono samples are duplicated into L/R slots; DMA feeds the
 *   PIO TX FIFO from a static double buffer refilled by DMA IRQs.
 * - RX: PIO samples DIN into 32-bit words; DMA fills a double buffer and
 *   the IRQ pushes the upper 16 bits of each left slot into a ring.
 *
 * Pins come from csstv_txrx_i2s_config_t (bclk_gpio, ws_gpio, sd). The PIO
 * side-set requires ws == bclk + 1 (consecutive pins).
 *
 * Only one I2S instance is supported (single PIO SM + DMA pair).
 */

/* Pre-assembled PIO programs (MicroPython rp2 machine_i2s, MIT). */
static const uint16_t pio_i2s_write_16_instructions[] = {
    59438, 24577, 2113, 28673, 63534, 28673, 6213, 24577
};
static const pio_program_t pio_i2s_write_16 = {
    pio_i2s_write_16_instructions,
    sizeof(pio_i2s_write_16_instructions) / sizeof(uint16_t),
    static_cast<int>(-1)
};

static const uint16_t pio_i2s_write_32_instructions[] = {
    59454, 24577, 2113, 28673, 63550, 28673, 6213, 24577
};
static const pio_program_t pio_i2s_write_32 = {
    pio_i2s_write_32_instructions,
    sizeof(pio_i2s_write_32_instructions) / sizeof(uint16_t),
    static_cast<int>(-1)
};

static const uint16_t pio_i2s_read_32_instructions[] = {
    57406, 18433, 65, 22529, 61502, 22529, 4165, 18433
};
static const pio_program_t pio_i2s_read_32 = {
    pio_i2s_read_32_instructions,
    sizeof(pio_i2s_read_32_instructions) / sizeof(uint16_t),
    static_cast<int>(-1)
};

static constexpr size_t kI2sDmaBufferSize = 256;
static constexpr size_t kI2sDmaHalfSize = kI2sDmaBufferSize / 2;
static constexpr size_t kI2sRingSize = 64;
static constexpr size_t kI2sRingMask = kI2sRingSize - 1;
static constexpr uint32_t kI2sSamplesPerFrame = 2;
static constexpr uint32_t kI2sPioInstrPerBit = 2;

/* Static DMA double-buffers (one per direction) to stay within 256-byte
 * driver_state. Only one TX and one RX instance may be active. */
static uint8_t g_i2s_tx_dma_buffer[kI2sDmaBufferSize];
static uint8_t g_i2s_rx_dma_buffer[kI2sDmaBufferSize];

class RpI2sDriver;

static RpI2sDriver *g_active_rp_i2s_tx = nullptr;
static RpI2sDriver *g_active_rp_i2s_rx = nullptr;

class RpI2sDriver : public TxRxDriver
{
public:
    RpI2sDriver()
        : initialized_(false),
          running_(false),
          direction_(TxRxDirection::kTx),
          sample_rate_(0),
          bclk_pin_(7),
          ws_pin_(8),
          sd_tx_pin_(6),
          sd_rx_pin_(6),
          pio_(nullptr),
          sm_(0),
          prog_offset_(0),
          dma_channel_{-1, -1},
          head_(0),
          tail_(0),
          overruns_(0)
    {
    }

    ~RpI2sDriver() override
    {
        deinit();
    }

    void set_pins(int bclk, int ws, int dout, int din)
    {
        if (bclk >= 0) bclk_pin_ = static_cast<uint8_t>(bclk);
        if (ws >= 0)  ws_pin_  = static_cast<uint8_t>(ws);
        /* sd pin chosen per direction in init() */
        sd_tx_pin_ = (dout >= 0) ? static_cast<uint8_t>(dout) : 6;
        sd_rx_pin_ = (din >= 0)  ? static_cast<uint8_t>(din)  : 6;
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        (void)buffer_size;

        if (sample_rate == 0U)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        /* PIO side-set requires consecutive BCLK/WS pins */
        if (ws_pin_ != static_cast<uint8_t>(bclk_pin_ + 1))
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        RpI2sDriver *&active = (direction == TxRxDirection::kTx)
            ? g_active_rp_i2s_tx : g_active_rp_i2s_rx;
        if (active != nullptr && active != this)
        {
            return CSSTV_ERROR_BUSY;
        }

        direction_ = direction;
        sample_rate_ = sample_rate;
        head_ = 0;
        tail_ = 0;
        overruns_ = 0;

        const pio_program_t *prog;
        uint8_t sd_pin;
        if (direction == TxRxDirection::kTx)
        {
            prog = &pio_i2s_write_16;
            sd_pin = sd_tx_pin_;
        }
        else
        {
            prog = &pio_i2s_read_32;
            sd_pin = sd_rx_pin_;
        }

        /* Find a PIO with a free SM and room for the program */
        PIO candidate = nullptr;
        for (int p = 0; p < NUM_PIOS; ++p)
        {
            PIO pio = (p == 0) ? pio0 : pio1;
            bool free_sm = false;
            for (uint8_t sm = 0; sm < NUM_PIO_STATE_MACHINES; ++sm)
            {
                if (!pio_sm_is_claimed(pio, sm)) { free_sm = true; break; }
            }
            if (free_sm && pio_can_add_program(pio, prog))
            {
                candidate = pio;
                break;
            }
        }
        if (candidate == nullptr)
        {
            return CSSTV_ERROR_BUSY;
        }

        pio_ = candidate;
        sm_ = pio_claim_unused_sm(pio_, false);
        prog_offset_ = pio_add_program(pio_, prog);
        pio_sm_init(pio_, sm_, prog_offset_, nullptr);

        pio_sm_config cfg = pio_get_default_sm_config();

        const uint32_t dma_bits = (direction == TxRxDirection::kTx) ? 16U : 32U;
        const float pio_freq = static_cast<float>(sample_rate_) *
            static_cast<float>(kI2sSamplesPerFrame) *
            static_cast<float>(dma_bits) *
            static_cast<float>(kI2sPioInstrPerBit);
        sm_config_set_clkdiv(&cfg, clock_get_hz(clk_sys) / pio_freq);

        if (direction == TxRxDirection::kTx)
        {
            sm_config_set_out_pins(&cfg, sd_pin, 1);
            sm_config_set_out_shift(&cfg, false, true, 16);
            sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
        }
        else
        {
            sm_config_set_in_pins(&cfg, sd_pin);
            sm_config_set_in_shift(&cfg, false, true, 32);
            sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_RX);
        }

        sm_config_set_sideset(&cfg, 2, false, false);
        sm_config_set_sideset_pins(&cfg, bclk_pin_);
        sm_config_set_wrap(&cfg, prog_offset_,
            prog_offset_ + prog->length - 1);
        pio_sm_set_config(pio_, sm_, &cfg);

        /* GPIO: BCLK/WS always outputs; SD out for TX, in for RX */
        pio_gpio_init(pio_, bclk_pin_);
        pio_gpio_init(pio_, ws_pin_);
        pio_gpio_init(pio_, sd_pin);
        gpio_set_dir(bclk_pin_, GPIO_OUT);
        gpio_set_dir(ws_pin_, GPIO_OUT);
        gpio_set_dir(sd_pin, (direction == TxRxDirection::kTx) ? GPIO_OUT : GPIO_IN);

        if (dma_configure() != CSSTV_OK)
        {
            pio_sm_unclaim(pio_, sm_);
            pio_remove_program(pio_, prog, prog_offset_);
            pio_ = nullptr;
            return CSSTV_ERROR_BUSY;
        }

        active = this;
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

        /* Prime both DMA halves so the stream starts immediately */
        if (direction_ == TxRxDirection::kTx)
        {
            feed_dma_half(0);
            feed_dma_half(1);
        }
        else
        {
            memset(g_i2s_rx_dma_buffer, 0, kI2sDmaBufferSize);
        }

        pio_sm_set_enabled(pio_, sm_, true);
        dma_channel_start(dma_channel_[0]);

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

        pio_sm_set_enabled(pio_, sm_, false);
        for (int i = 0; i < 2; ++i)
        {
            if (dma_channel_[i] >= 0)
            {
                dma_channel_abort(dma_channel_[i]);
            }
        }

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
            uint8_t next = (head + 1) & kI2sRingMask;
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
            tail = (tail + 1) & kI2sRingMask;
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
            size_t used = (head - tail) & kI2sRingMask;
            return (kI2sRingSize - 1) - used;
        }
        return (head - tail) & kI2sRingMask;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }

        if (initialized_)
        {
            dma_deconfigure();
            if (pio_ != nullptr)
            {
                pio_sm_set_enabled(pio_, sm_, false);
                pio_sm_unclaim(pio_, sm_);
                pio_remove_program(pio_,
                    (direction_ == TxRxDirection::kTx) ? &pio_i2s_write_16 : &pio_i2s_read_32,
                    prog_offset_);
                pio_ = nullptr;
            }
            if (g_active_rp_i2s_tx == this) g_active_rp_i2s_tx = nullptr;
            if (g_active_rp_i2s_rx == this) g_active_rp_i2s_rx = nullptr;
            initialized_ = false;
        }
    }

    /* ---- DMA IRQ helpers (called from static handlers) ---- */

    void on_dma_tx_half(uint8_t half)
    {
        feed_dma_half(half);
        rearm_tx_channel(dma_channel_[half]);
    }

    void on_dma_rx_half(uint8_t half)
    {
        empty_dma_half(half);
        rearm_rx_channel(dma_channel_[half]);
    }

    void handle_dma_irq(uint32_t irq_index)
    {
        for (uint32_t ch = 0; ch < DMA_NUM_CHANNELS; ++ch)
        {
            if (!dma_irqn_get_channel_status(irq_index, ch))
            {
                continue;
            }
            for (int i = 0; i < 2; ++i)
            {
                if (dma_channel_[i] == static_cast<int>(ch))
                {
                    dma_irqn_acknowledge_channel(irq_index, ch);
                    if (direction_ == TxRxDirection::kTx)
                    {
                        on_dma_tx_half(static_cast<uint8_t>(i));
                    }
                    else
                    {
                        on_dma_rx_half(static_cast<uint8_t>(i));
                    }
                    return;
                }
            }
        }
    }

private:
    static constexpr size_t kWordsPerHalf16 = kI2sDmaHalfSize / 2; /* 64 */
    static constexpr size_t kWordsPerHalf32 = kI2sDmaHalfSize / 4; /* 32 */
    static constexpr size_t kFramesPerHalfRx = kI2sDmaHalfSize / 8; /* 16 */

    uint8_t *dma_buffer()
    {
        return (direction_ == TxRxDirection::kTx)
            ? g_i2s_tx_dma_buffer : g_i2s_rx_dma_buffer;
    }

    void feed_dma_half(uint8_t half)
    {
        uint16_t *dst = reinterpret_cast<uint16_t *>(
            dma_buffer() + half * kI2sDmaHalfSize);

        /* 32 mono frames per half: each sample duplicated to L and R */
        for (size_t i = 0; i < 32; ++i)
        {
            uint8_t tail = tail_;
            if (tail != head_)
            {
                dst[i * 2] = static_cast<uint16_t>(ring_[tail]);
                dst[i * 2 + 1] = dst[i * 2];
                tail_ = (tail + 1) & kI2sRingMask;
            }
            else
            {
                dst[i * 2] = 0;
                dst[i * 2 + 1] = 0;
                overruns_++;
            }
        }
    }

    void empty_dma_half(uint8_t half)
    {
        const uint32_t *src = reinterpret_cast<const uint32_t *>(
            dma_buffer() + half * kI2sDmaHalfSize);

        for (size_t i = 0; i < kFramesPerHalfRx; ++i)
        {
            /* 16-bit audio is left-justified in the upper half of each
             * 32-bit left-channel word */
            int16_t sample = static_cast<int16_t>(src[i * 2] >> 16);

            uint8_t next = (head_ + 1) & kI2sRingMask;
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

    void rearm_tx_channel(int ch)
    {
        if (ch < 0) return;
        uint8_t half = (ch == dma_channel_[0]) ? 0 : 1;
        dma_channel_set_read_addr(ch,
            dma_buffer() + half * kI2sDmaHalfSize, false);
        dma_channel_set_trans_count(ch, kWordsPerHalf16, false);
    }

    void rearm_rx_channel(int ch)
    {
        if (ch < 0) return;
        uint8_t half = (ch == dma_channel_[0]) ? 0 : 1;
        dma_channel_set_write_addr(ch,
            dma_buffer() + half * kI2sDmaHalfSize, false);
        dma_channel_set_trans_count(ch, kWordsPerHalf32, false);
    }

    csstv_status_t dma_configure()
    {
        for (int i = 0; i < 2; ++i)
        {
            dma_channel_[i] = dma_claim_unused_channel(false);
            if (dma_channel_[i] < 0)
            {
                for (int j = 0; j < i; ++j)
                {
                    dma_channel_unclaim(dma_channel_[j]);
                    dma_channel_[j] = -1;
                }
                return CSSTV_ERROR_BUSY;
            }
        }

        const bool is_tx = (direction_ == TxRxDirection::kTx);
        const uint32_t dreq = pio_get_dreq(pio_, sm_, is_tx);
        const size_t words = is_tx ? kWordsPerHalf16 : kWordsPerHalf32;
        const enum dma_data_size size = is_tx ? DMA_SIZE_16 : DMA_SIZE_32;

        for (int i = 0; i < 2; ++i)
        {
            int ch = dma_channel_[i];
            int next = dma_channel_[(i + 1) % 2];

            dma_channel_config cfg = dma_channel_get_default_config(ch);
            channel_config_set_transfer_data_size(&cfg, size);
            channel_config_set_chain_to(&cfg, next);

            uint8_t *half = dma_buffer() + i * kI2sDmaHalfSize;
            if (is_tx)
            {
                channel_config_set_dreq(&cfg, dreq);
                channel_config_set_read_increment(&cfg, true);
                channel_config_set_write_increment(&cfg, false);
                dma_channel_configure(ch, &cfg,
                    const_cast<void *>(static_cast<const volatile void *>(&pio_->txf[sm_])),
                    half, words, false);
            }
            else
            {
                channel_config_set_dreq(&cfg, dreq);
                channel_config_set_read_increment(&cfg, false);
                channel_config_set_write_increment(&cfg, true);
                dma_channel_configure(ch, &cfg, half,
                    static_cast<const volatile void *>(&pio_->rxf[sm_]), words, false);
            }
        }

        /* Enable both DMA IRQs and route channel completions to handlers */
        irq_set_exclusive_handler(DMA_IRQ_0, dma_irq0_dispatch);
        irq_set_exclusive_handler(DMA_IRQ_1, dma_irq1_dispatch);
        irq_set_enabled(DMA_IRQ_0, true);
        irq_set_enabled(DMA_IRQ_1, true);
        for (int i = 0; i < 2; ++i)
        {
            int irq_index = (dma_channel_[i] < 8) ? 0 : 1;
            dma_irqn_acknowledge_channel(irq_index, dma_channel_[i]);
            dma_irqn_set_channel_enabled(irq_index, dma_channel_[i], true);
        }

        return CSSTV_OK;
    }

    void dma_deconfigure()
    {
        irq_set_enabled(DMA_IRQ_0, false);
        irq_set_enabled(DMA_IRQ_1, false);

        for (int i = 0; i < 2; ++i)
        {
            int ch = dma_channel_[i];
            if (ch >= 0)
            {
                int irq_index = (ch < 8) ? 0 : 1;
                dma_irqn_set_channel_enabled(irq_index, ch, false);
                dma_channel_abort(ch);
                dma_channel_unclaim(ch);
                dma_channel_[i] = -1;
            }
        }
    }

    static void dma_irq0_dispatch()
    {
        dispatch_dma_irq(0);
    }

    static void dma_irq1_dispatch()
    {
        dispatch_dma_irq(1);
    }

    static void dispatch_dma_irq(uint32_t irq_index)
    {
        /* handle_dma_irq() only acts on channels owned by the driver, so
         * it is safe to offer the IRQ to both active instances. */
        if (g_active_rp_i2s_tx != nullptr)
        {
            g_active_rp_i2s_tx->handle_dma_irq(irq_index);
        }
        if (g_active_rp_i2s_rx != nullptr)
        {
            g_active_rp_i2s_rx->handle_dma_irq(irq_index);
        }
    }

    bool initialized_;
    bool running_;
    TxRxDirection direction_;
    uint32_t sample_rate_;
    uint8_t bclk_pin_;
    uint8_t ws_pin_;
    uint8_t sd_tx_pin_;
    uint8_t sd_rx_pin_;

    PIO pio_;
    uint32_t sm_;
    uint32_t prog_offset_;
    int dma_channel_[2];

    volatile uint8_t head_;
    volatile uint8_t tail_;
    volatile uint16_t overruns_;
    csstv_sample_t ring_[kI2sRingSize];
};

TxRxDriver *create_i2s_txrx_driver(
    void *driver_state,
    size_t driver_state_size,
    const void *config,
    size_t config_size)
{
    if (driver_state == nullptr ||
        driver_state_size < sizeof(RpI2sDriver))
    {
        return nullptr;
    }

    RpI2sDriver *driver = new (driver_state) RpI2sDriver();

    if (config != nullptr &&
        config_size >= sizeof(csstv_txrx_i2s_config_t))
    {
        const csstv_txrx_i2s_config_t *i2s =
            static_cast<const csstv_txrx_i2s_config_t *>(config);
        driver->set_pins(
            i2s->bclk_gpio,
            i2s->ws_gpio,
            i2s->dout_gpio,
            i2s->din_gpio);
    }

    return driver;
}

} /* namespace csstv */

#endif /* CSSTV_ARM_PLATFORM_RP2XXX */
#endif /* defined(__arm__) && CSSTV_ENABLE_TXRX */
