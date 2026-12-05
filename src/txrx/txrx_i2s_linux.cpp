#include "csstv_txrx_driver.h"

#if defined(__linux__) && CSSTV_ENABLE_ALSA && CSSTV_ENABLE_TXRX

#include <alsa/asoundlib.h>
#include <new>
#include <string.h>

namespace csstv {

/*
 * Linux ALSA PCM TX/RX Driver
 *
 * Provides I2S-class audio on Linux systems (Raspberry Pi OS, x86-64
 * embedded Linux, etc.) through the default ALSA PCM device.
 *
 * - TX: snd_pcm_writei() playback
 * - RX: snd_pcm_readi() capture
 * - Format: S16_LE, mono, hardware sample rate
 *
 * This is a blocking-call driver; for low-latency real-time use, feed it
 * from a dedicated audio thread.
 */
class LinuxAlsaAudioDriver : public TxRxDriver
{
public:
    LinuxAlsaAudioDriver()
        : initialized_(false),
          running_(false),
          pcm_(nullptr),
          direction_(TxRxDirection::kTx)
    {
    }

    ~LinuxAlsaAudioDriver() override
    {
        deinit();
    }

    csstv_status_t init(
        TxRxDirection direction,
        uint32_t sample_rate,
        uint32_t buffer_size) override
    {
        if (sample_rate == 0U || buffer_size == 0U)
        {
            return CSSTV_ERROR_INVALID_PARAM;
        }

        direction_ = direction;

        snd_pcm_stream_t stream = (direction == TxRxDirection::kTx)
            ? SND_PCM_STREAM_PLAYBACK
            : SND_PCM_STREAM_CAPTURE;

        int err = snd_pcm_open(&pcm_, "default", stream, 0);
        if (err < 0)
        {
            pcm_ = nullptr;
            return CSSTV_ERROR_NOT_READY;
        }

        snd_pcm_hw_params_t *params = nullptr;
        snd_pcm_hw_params_alloca(&params);

        err = snd_pcm_hw_params_any(pcm_, params);
        if (err < 0)
        {
            snd_pcm_close(pcm_);
            pcm_ = nullptr;
            return CSSTV_ERROR_NOT_READY;
        }

        snd_pcm_hw_params_set_access(pcm_, params, SND_PCM_ACCESS_RW_INTERLEAVED);
        snd_pcm_hw_params_set_format(pcm_, params, SND_PCM_FORMAT_S16_LE);
        snd_pcm_hw_params_set_channels(pcm_, params, 1U);
        snd_pcm_hw_params_set_rate(pcm_, params, sample_rate, 0);

        snd_pcm_uframes_t period = buffer_size;
        snd_pcm_uframes_t buffer = period * 4U;
        snd_pcm_hw_params_set_period_size_near(pcm_, params, &period, nullptr);
        snd_pcm_hw_params_set_buffer_size_near(pcm_, params, &buffer);

        err = snd_pcm_hw_params(pcm_, params);
        if (err < 0)
        {
            snd_pcm_close(pcm_);
            pcm_ = nullptr;
            return CSSTV_ERROR_NOT_READY;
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

        snd_pcm_prepare(pcm_);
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

        snd_pcm_drop(pcm_);
        running_ = false;
        return CSSTV_OK;
    }

    csstv_status_t write(
        const csstv_sample_t *samples,
        size_t count,
        size_t *written) override
    {
        if (!initialized_ || !running_ || direction_ != TxRxDirection::kTx)
        {
            return CSSTV_ERROR_NOT_READY;
        }
        if (samples == nullptr || written == nullptr)
        {
            return CSSTV_ERROR_INVALID_ARGUMENT;
        }

        snd_pcm_sframes_t frames = snd_pcm_writei(
            pcm_, samples, static_cast<snd_pcm_uframes_t>(count));

        if (frames == -EPIPE)
        {
            snd_pcm_prepare(pcm_);
            *written = 0;
            return CSSTV_OK;
        }
        if (frames < 0)
        {
            *written = 0;
            return CSSTV_ERROR_NOT_READY;
        }

        *written = static_cast<size_t>(frames);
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

        snd_pcm_sframes_t frames = snd_pcm_readi(
            pcm_, samples, static_cast<snd_pcm_uframes_t>(capacity));

        if (frames == -EPIPE)
        {
            snd_pcm_prepare(pcm_);
            *consumed = 0;
            return CSSTV_OK;
        }
        if (frames < 0)
        {
            *consumed = 0;
            return CSSTV_ERROR_NOT_READY;
        }

        *consumed = static_cast<size_t>(frames);
        return CSSTV_OK;
    }

    bool is_running() const override
    {
        return running_;
    }

    size_t available() const override
    {
        if (!initialized_ || pcm_ == nullptr)
        {
            return 0;
        }
        snd_pcm_sframes_t frames = snd_pcm_avail_update(pcm_);
        return frames > 0 ? static_cast<size_t>(frames) : 0;
    }

    void deinit() override
    {
        if (running_)
        {
            stop();
        }
        if (pcm_ != nullptr)
        {
            snd_pcm_drain(pcm_);
            snd_pcm_close(pcm_);
            pcm_ = nullptr;
        }
        initialized_ = false;
    }

private:
    bool initialized_;
    bool running_;
    snd_pcm_t *pcm_;
    TxRxDirection direction_;
};

TxRxDriver *create_i2s_txrx_driver(
    void *driver_state,
    size_t driver_state_size,
    const void *config,
    size_t config_size)
{
    (void)config;
    (void)config_size;

    if (driver_state == nullptr || driver_state_size < sizeof(LinuxAlsaAudioDriver))
    {
        return nullptr;
    }
    return new (driver_state) LinuxAlsaAudioDriver();
}

} /* namespace csstv */

#endif /* __linux__ && CSSTV_ENABLE_ALSA && CSSTV_ENABLE_TXRX */
