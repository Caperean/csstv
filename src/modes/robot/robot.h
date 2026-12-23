#ifndef CSSTV_MODES_ROBOT_H
#define CSSTV_MODES_ROBOT_H

#include "csstv.h"
#include "csstv_mode_driver.h"
#include "image_reader.h"
#include "tone_generator.h"

#include <stddef.h>
#include <stdint.h>

namespace csstv {
namespace robot {

/*
 * Robot family frame parameters. B&W modes transmit a single
 * luminance scan per line; color modes transmit luma plus one or two
 * half-resolution chroma scans per line. All modes share the same
 * VIS header format as PD (7-bit code, LSB first, even parity).
 *
 * Timing figures follow the Dayton/OK2MNM-derived Robot specification
 * (the same source used by sstv encoders such as Robot36/Robot72).
 */
struct ModeParams
{
    csstv_mode_t mode;
    uint16_t width;
    uint16_t height;

    uint8_t vis_code; /* 7-bit VIS code, sent LSB-first with even parity */

    bool color;              /* false: monochrome luminance-only modes */
    bool alternating_chroma; /* true: one chroma per line, R-Y on even
                                lines / B-Y on odd, shared per line pair */

    double sync_ms;          /* 1200 Hz line sync */
    double porch_ms;         /* 1500 Hz porch before the scan (0 if none) */
    double luma_ms;          /* scan duration for luma (or mono) */

    double chroma_ms;        /* scan duration per chroma component */
    double separator_ms;     /* separator burst before each chroma scan */
    double chroma_porch_ms;  /* blanking tone between separator and chroma */
};

/* One declaration per mode, defined in robot_modes.cpp, and only
 * compiled in when that mode is enabled for encoding and/or decoding. */
#if CSSTV_ENCODER_MODE_ROBOT_BW8 || CSSTV_DECODER_MODE_ROBOT_BW8
extern const ModeParams kRobotBw8Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_BW12 || CSSTV_DECODER_MODE_ROBOT_BW12
extern const ModeParams kRobotBw12Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_BW24 || CSSTV_DECODER_MODE_ROBOT_BW24
extern const ModeParams kRobotBw24Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_BW36 || CSSTV_DECODER_MODE_ROBOT_BW36
extern const ModeParams kRobotBw36Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C12 || CSSTV_DECODER_MODE_ROBOT_C12
extern const ModeParams kRobotC12Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C24 || CSSTV_DECODER_MODE_ROBOT_C24
extern const ModeParams kRobotC24Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C36 || CSSTV_DECODER_MODE_ROBOT_C36
extern const ModeParams kRobotC36Params;
#endif
#if CSSTV_ENCODER_MODE_ROBOT_C72 || CSSTV_DECODER_MODE_ROBOT_C72
extern const ModeParams kRobotC72Params;
#endif

/* Looks up the params for `mode` among the modes enabled in this
 * build. Returns nullptr if `mode` isn't a Robot mode or isn't enabled. */
const ModeParams *find_params(csstv_mode_t mode);

#if CSSTV_ENABLE_DECODER
/* Looks up the params for `mode` among decoder modes enabled in this
 * build. Returns nullptr if `mode` isn't a Robot mode or isn't enabled. */
const ModeParams *find_decoder_params(csstv_mode_t mode);
#endif

/* Fills `info` for `mode` (dimensions + nominal transmission time). */
csstv_status_t make_mode_info(csstv_mode_t mode, csstv_mode_info_t *info);

/* Placement-constructs a Driver for `mode` into `storage`. */
ModeDriver *create(csstv_mode_t mode, void *storage, size_t storage_size);

/*
 * Generic Robot encoder. One instance handles any Robot variant;
 * behavior is entirely driven by the ModeParams it's constructed with.
 *
 * Generation is a pull-based state machine (see next_segment() in
 * robot.cpp) so read() can be called with buffers of any size and will
 * resume mid-tone across calls; ToneGenerator's own phase continuity
 * keeps the synthesized audio glitch-free across those calls too.
 */
class Driver final : public ModeDriver
{
public:
    explicit Driver(const ModeParams &params); /* stores &params */

    csstv_status_t begin(const csstv_image_t &image, uint32_t sample_rate) override;
    csstv_status_t read(csstv_sample_t *out, size_t capacity, size_t *written) override;
    bool finished() const override;
    csstv_status_t reset() override;

private:
    enum class Stage : uint8_t
    {
        kVisHeader,
        kLineSync,
        kLinePorch,
        kLineLuma,
        kLineMono,
        /* Chroma sub-states (color modes only). */
        kChromaSeparator,
        kChromaPorch,
        kChromaScan,
        kDone
    };

    struct Segment
    {
        double freq_hz;
        double duration_ms;
    };

    static constexpr size_t kVisSegmentCount = 13U; /* 3 fixed + start + 7 bits + parity + stop */

    void build_vis_segments();
    void restart_scan();

    /* Produces the next (frequency, duration) segment and advances
     * internal cursors. Returns false once nothing remains. */
    bool next_segment(double &freq_hz, double &duration_ms);

    double luma_frequency(uint16_t x, uint16_t y) const;
    double mono_frequency(uint16_t x, uint16_t y) const;
    double chroma_frequency(uint16_t cx, uint8_t component, uint32_t line) const;

    /* Points at the static per-mode table entry -- storing a pointer
     * rather than a copy keeps the driver inside EncoderState's fixed
     * driver_state buffer. */
    const ModeParams *params_;
    ImageReader reader_;
    ToneGenerator tone_;

    uint32_t sample_rate_ = 0U;
    double luma_pixel_duration_ms_ = 0.0;
    double chroma_pixel_duration_ms_ = 0.0;
    uint16_t chroma_width_ = 0U;
    uint32_t line_count_ = 0U;

    /* Same cumulative-rounding model as the PD encoder. */
    double ideal_elapsed_samples_ = 0.0;
    size_t rounded_elapsed_samples_ = 0U;

    Segment vis_segments_[kVisSegmentCount]{};
    uint8_t vis_index_ = 0U;

    Stage stage_ = Stage::kDone;
    uint32_t line_ = 0U;
    uint16_t pixel_index_ = 0U;
    uint16_t chroma_index_ = 0U;
    uint8_t chroma_component_ = 0U; /* 0 = R-Y, 1 = B-Y */

    double current_freq_hz_ = 0.0;
    size_t segment_remaining_samples_ = 0U;

    bool finished_ = true;
};

} /* namespace robot */
} /* namespace csstv */

#endif /* CSSTV_MODES_ROBOT_H */
