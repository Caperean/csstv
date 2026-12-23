#include "robot.h"

#include "csstv_freestanding_runtime_support.h"

/*
 * <new> is unavailable when CSSTV_NO_CXX_STDLIB is set (auto for AVR /
 * RISC-V, or forced by CI). Placement new is declared by the
 * freestanding support header in that case.
 */
#if !CSSTV_NO_CXX_STDLIB
#include <new>
#endif

namespace csstv {
namespace robot {

namespace {

/*
 * Robot tone constants. The FM video band is the same 1500-2300 Hz
 * range used by the PD family; 1200 Hz is sync and 1900 Hz is the
 * VIS/chroma blanking tone. Chroma separators are 1500 Hz ahead of
 * R-Y and 2300 Hz ahead of B-Y, which is how receivers tell the two
 * components apart on alternating-chroma modes.
 */
constexpr double kSyncFreqHz = 1200.0;
constexpr double kPorchFreqHz = 1500.0;
constexpr double kChromaBlankFreqHz = 1900.0;
constexpr double kSeparatorCrFreqHz = 1500.0;
constexpr double kSeparatorCbFreqHz = 2300.0;

constexpr double kVisLeaderFreqHz = 1900.0;
constexpr double kVisLeaderDurationMs = 300.0;
constexpr double kVisBreakFreqHz = 1200.0;
constexpr double kVisBreakDurationMs = 10.0;
constexpr double kVisBitDurationMs = 30.0;
constexpr double kVisZeroFreqHz = 1300.0;
constexpr double kVisOneFreqHz = 1100.0;

constexpr double kLevelToFreqMin = 1500.0;
constexpr double kLevelToFreqSpan = 800.0; /* 2300 - 1500 */

double level_to_freq(double level_0_255)
{
    double clamped = level_0_255;
    if (clamped < 0.0)
    {
        clamped = 0.0;
    }
    if (clamped > 255.0)
    {
        clamped = 255.0;
    }
    return kLevelToFreqMin + (clamped / 255.0) * kLevelToFreqSpan;
}

/* Same full-range BT.601 conversion as the PD family. */
double luma(const RGB8 &p)
{
    return 0.299 * p.r + 0.587 * p.g + 0.114 * p.b;
}

double chroma_cr(const RGB8 &p)
{
    return 128.0 + 0.500000 * p.r - 0.418688 * p.g - 0.081312 * p.b;
}

double chroma_cb(const RGB8 &p)
{
    return 128.0 - 0.168736 * p.r - 0.331264 * p.g + 0.500000 * p.b;
}

double chroma_value(uint8_t component, const RGB8 &p)
{
    return (component == 0U) ? chroma_cr(p) : chroma_cb(p);
}

} /* namespace */

Driver::Driver(const ModeParams &params) : params_(&params) {}

void Driver::build_vis_segments()
{
    size_t idx = 0U;

    vis_segments_[idx++] = {kVisLeaderFreqHz, kVisLeaderDurationMs};
    vis_segments_[idx++] = {kVisBreakFreqHz, kVisBreakDurationMs};
    vis_segments_[idx++] = {kVisLeaderFreqHz, kVisLeaderDurationMs};
    vis_segments_[idx++] = {kSyncFreqHz, kVisBitDurationMs}; /* start bit */

    uint8_t ones = 0U;
    for (uint8_t bit = 0U; bit < 7U; ++bit)
    {
        const bool one = ((params_->vis_code >> bit) & 0x01U) != 0U; /* LSB first */
        if (one)
        {
            ++ones;
        }
        vis_segments_[idx++] = {one ? kVisOneFreqHz : kVisZeroFreqHz, kVisBitDurationMs};
    }

    /* Even parity: the parity bit makes the total count of 1 bits even. */
    const bool parity_one = (ones % 2U) != 0U;
    vis_segments_[idx++] = {parity_one ? kVisOneFreqHz : kVisZeroFreqHz, kVisBitDurationMs};
    vis_segments_[idx++] = {kSyncFreqHz, kVisBitDurationMs}; /* stop bit */

    /* idx must land exactly on kVisSegmentCount; a mismatch means the
     * segment table above and its declared size have drifted apart. */
    (void)idx;
}

void Driver::restart_scan()
{
    vis_index_ = 0U;
    stage_ = Stage::kVisHeader;
    line_ = 0U;
    pixel_index_ = 0U;
    chroma_index_ = 0U;
    chroma_component_ = 0U;
    segment_remaining_samples_ = 0U;
    current_freq_hz_ = 0.0;
    ideal_elapsed_samples_ = 0.0;
    rounded_elapsed_samples_ = 0U;
    finished_ = false;
}

csstv_status_t Driver::begin(const csstv_image_t &image, uint32_t sample_rate)
{
    if (sample_rate == 0U)
    {
        return CSSTV_ERROR_INVALID_SAMPLE_RATE;
    }

    if (image.width != params_->width || image.height != params_->height)
    {
        return CSSTV_ERROR_INVALID_IMAGE;
    }

    reader_ = ImageReader(image);
    sample_rate_ = sample_rate;
    tone_.init(sample_rate);
    tone_.reset_phase();

    luma_pixel_duration_ms_ = params_->luma_ms / static_cast<double>(params_->width);
    chroma_width_ = static_cast<uint16_t>(params_->width / 2U);
    chroma_pixel_duration_ms_ = params_->chroma_ms / static_cast<double>(chroma_width_);
    line_count_ = static_cast<uint32_t>(params_->height);

    build_vis_segments();
    restart_scan();

    return CSSTV_OK;
}

csstv_status_t Driver::reset()
{
    tone_.reset_phase();
    restart_scan();
    return CSSTV_OK;
}

double Driver::luma_frequency(uint16_t x, uint16_t y) const
{
    return level_to_freq(luma(reader_.pixel(x, y)));
}

double Driver::mono_frequency(uint16_t x, uint16_t y) const
{
    return luma_frequency(x, y);
}

double Driver::chroma_frequency(uint16_t cx, uint8_t component, uint32_t line) const
{
    double sum = 0.0;
    uint32_t count = 0U;

    if (params_->alternating_chroma)
    {
        /* Chroma is shared by the line pair: average the 2x2 block. */
        const uint16_t y0 = static_cast<uint16_t>(line & ~1U);
        const uint16_t x0 = static_cast<uint16_t>(cx * 2U);
        for (uint16_t dy = 0U; dy < 2U; ++dy)
        {
            for (uint16_t dx = 0U; dx < 2U; ++dx)
            {
                sum += chroma_value(component, reader_.pixel(
                                               static_cast<uint16_t>(x0 + dx),
                                               static_cast<uint16_t>(y0 + dy)));
                ++count;
            }
        }
    }
    else
    {
        /* Full vertical resolution, half horizontal: average 2 px. */
        const uint16_t x0 = static_cast<uint16_t>(cx * 2U);
        for (uint16_t dx = 0U; dx < 2U; ++dx)
        {
            sum += chroma_value(component, reader_.pixel(
                                           static_cast<uint16_t>(x0 + dx),
                                           static_cast<uint16_t>(line)));
            ++count;
        }
    }

    return level_to_freq(sum / static_cast<double>(count));
}

bool Driver::next_segment(double &freq_hz, double &duration_ms)
{
    for (;;)
    {
        switch (stage_)
        {
            case Stage::kVisHeader:
            {
                if (vis_index_ >= kVisSegmentCount)
                {
                    stage_ = Stage::kLineSync;
                    continue;
                }
                freq_hz = vis_segments_[vis_index_].freq_hz;
                duration_ms = vis_segments_[vis_index_].duration_ms;
                ++vis_index_;
                return true;
            }

            case Stage::kLineSync:
            {
                if (line_ >= line_count_)
                {
                    stage_ = Stage::kDone;
                    return false;
                }
                freq_hz = kSyncFreqHz;
                duration_ms = params_->sync_ms;
                stage_ = Stage::kLinePorch;
                return true;
            }

            case Stage::kLinePorch:
            {
                if (params_->porch_ms <= 0.0)
                {
                    stage_ = params_->color ? Stage::kLineLuma : Stage::kLineMono;
                    continue;
                }
                freq_hz = kPorchFreqHz;
                duration_ms = params_->porch_ms;
                pixel_index_ = 0U;
                stage_ = params_->color ? Stage::kLineLuma : Stage::kLineMono;
                return true;
            }

            case Stage::kLineLuma:
            {
                freq_hz = luma_frequency(pixel_index_, static_cast<uint16_t>(line_));
                duration_ms = luma_pixel_duration_ms_;
                if (++pixel_index_ >= params_->width)
                {
                    pixel_index_ = 0U;
                    /* Alternating modes carry one chroma per line:
                     * R-Y on even lines, B-Y on odd lines. */
                    chroma_component_ = params_->alternating_chroma
                                            ? static_cast<uint8_t>(line_ & 1U)
                                            : 0U;
                    chroma_index_ = 0U;
                    stage_ = Stage::kChromaSeparator;
                }
                return true;
            }

            case Stage::kLineMono:
            {
                freq_hz = mono_frequency(pixel_index_, static_cast<uint16_t>(line_));
                duration_ms = luma_pixel_duration_ms_;
                if (++pixel_index_ >= params_->width)
                {
                    pixel_index_ = 0U;
                    ++line_;
                    stage_ = Stage::kLineSync;
                }
                return true;
            }

            case Stage::kChromaSeparator:
            {
                freq_hz = (chroma_component_ == 0U) ? kSeparatorCrFreqHz
                                                  : kSeparatorCbFreqHz;
                duration_ms = params_->separator_ms;
                stage_ = Stage::kChromaPorch;
                return true;
            }

            case Stage::kChromaPorch:
            {
                if (params_->chroma_porch_ms <= 0.0)
                {
                    stage_ = Stage::kChromaScan;
                    continue;
                }
                freq_hz = kChromaBlankFreqHz;
                duration_ms = params_->chroma_porch_ms;
                stage_ = Stage::kChromaScan;
                return true;
            }

            case Stage::kChromaScan:
            {
                freq_hz = chroma_frequency(chroma_index_, chroma_component_, line_);
                duration_ms = chroma_pixel_duration_ms_;
                if (++chroma_index_ >= chroma_width_)
                {
                    chroma_index_ = 0U;
                    if (!params_->alternating_chroma && chroma_component_ == 0U)
                    {
                        /* Sequential modes send R-Y then B-Y per line. */
                        chroma_component_ = 1U;
                        stage_ = Stage::kChromaSeparator;
                    }
                    else
                    {
                        ++line_;
                        stage_ = Stage::kLineSync;
                    }
                }
                return true;
            }

            case Stage::kDone:
            default:
                return false;
        }
    }
}

csstv_status_t Driver::read(csstv_sample_t *out, size_t capacity, size_t *written)
{
    size_t total = 0U;

    while (total < capacity)
    {
        if (segment_remaining_samples_ == 0U)
        {
            double freq_hz;
            double duration_ms;

            if (!next_segment(freq_hz, duration_ms))
            {
                finished_ = true;
                break;
            }

            current_freq_hz_ = freq_hz;

            /* Round the *cumulative* elapsed time, not this segment in
             * isolation -- see the comment on these fields in robot.h. */
            ideal_elapsed_samples_ += duration_ms * 0.001 * static_cast<double>(sample_rate_);
            const size_t target_rounded = static_cast<size_t>(ideal_elapsed_samples_ + 0.5);
            segment_remaining_samples_ = target_rounded - rounded_elapsed_samples_;
            rounded_elapsed_samples_ = target_rounded;

            if (segment_remaining_samples_ == 0U)
            {
                continue; /* degenerate (rounds-to-zero) segment; skip it */
            }
        }

        const size_t remaining = capacity - total;
        const size_t n = (remaining < segment_remaining_samples_) ? remaining : segment_remaining_samples_;
        tone_.generate(current_freq_hz_, n, out + total);

        total += n;
        segment_remaining_samples_ -= n;
    }

    *written = total;
    return CSSTV_OK;
}

bool Driver::finished() const
{
    return finished_;
}

/* -------------------------------------------------------------------- */
/* Mode table / dispatch                                                */
/* -------------------------------------------------------------------- */

const ModeParams *find_params(csstv_mode_t mode)
{
    switch (mode)
    {
#if CSSTV_ENCODER_MODE_ROBOT_BW8
        case CSSTV_MODE_ROBOT_BW8:
            return &kRobotBw8Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_BW12
        case CSSTV_MODE_ROBOT_BW12:
            return &kRobotBw12Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_BW24
        case CSSTV_MODE_ROBOT_BW24:
            return &kRobotBw24Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_BW36
        case CSSTV_MODE_ROBOT_BW36:
            return &kRobotBw36Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C12
        case CSSTV_MODE_ROBOT_C12:
            return &kRobotC12Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C24
        case CSSTV_MODE_ROBOT_C24:
            return &kRobotC24Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C36
        case CSSTV_MODE_ROBOT_C36:
            return &kRobotC36Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C72
        case CSSTV_MODE_ROBOT_C72:
            return &kRobotC72Params;
#endif
        default:
            return nullptr;
    }
}

csstv_status_t make_mode_info(csstv_mode_t mode, csstv_mode_info_t *info)
{
    const ModeParams *params = find_params(mode);
#if CSSTV_ENABLE_DECODER
    if (params == nullptr)
    {
        params = find_decoder_params(mode);
    }
#endif
    if (params == nullptr)
    {
        return CSSTV_ERROR_UNSUPPORTED_MODE;
    }

    /* leader + break + leader + (start + 7 bits + parity + stop) * 30ms */
    constexpr double kVisHeaderMs =
        kVisLeaderDurationMs + kVisBreakDurationMs + kVisLeaderDurationMs + 10.0 * kVisBitDurationMs;

    double line_ms = params->sync_ms + params->porch_ms + params->luma_ms;
    if (params->color)
    {
        const uint32_t chroma_count = params->alternating_chroma ? 1U : 2U;
        line_ms += static_cast<double>(chroma_count) *
                   (params->separator_ms + params->chroma_porch_ms + params->chroma_ms);
    }

    const double total_ms = kVisHeaderMs + static_cast<double>(params->height) * line_ms;

    info->mode = params->mode;
    info->width = params->width;
    info->height = params->height;
    info->duration_ms = static_cast<uint32_t>(total_ms + 0.5);

    return CSSTV_OK;
}

ModeDriver *create(csstv_mode_t mode, void *storage, size_t storage_size)
{
    const ModeParams *params = find_params(mode);
    if (params == nullptr)
    {
        return nullptr;
    }

    if (storage_size < sizeof(Driver))
    {
        return nullptr;
    }

    return new (storage) Driver(*params);
}

#if CSSTV_ENABLE_DECODER

const ModeParams *find_decoder_params(csstv_mode_t mode)
{
    switch (mode)
    {
#if CSSTV_DECODER_MODE_ROBOT_BW8
        case CSSTV_MODE_ROBOT_BW8:
            return &kRobotBw8Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_BW12
        case CSSTV_MODE_ROBOT_BW12:
            return &kRobotBw12Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_BW24
        case CSSTV_MODE_ROBOT_BW24:
            return &kRobotBw24Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_BW36
        case CSSTV_MODE_ROBOT_BW36:
            return &kRobotBw36Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_C12
        case CSSTV_MODE_ROBOT_C12:
            return &kRobotC12Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_C24
        case CSSTV_MODE_ROBOT_C24:
            return &kRobotC24Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_C36
        case CSSTV_MODE_ROBOT_C36:
            return &kRobotC36Params;
#endif
#if CSSTV_DECODER_MODE_ROBOT_C72
        case CSSTV_MODE_ROBOT_C72:
            return &kRobotC72Params;
#endif
        default:
            return nullptr;
    }
}

#endif /* CSSTV_ENABLE_DECODER */

} /* namespace robot */
} /* namespace csstv */
