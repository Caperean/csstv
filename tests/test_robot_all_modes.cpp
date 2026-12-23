#include "test_framework.h"
#include "pd_test_helpers.h"

#include "csstv.h"
#include "robot/robot.h"

#include <cmath>
#include <cstdio>
#include <vector>

using pd_test::RGB;

namespace {

struct ModeCase
{
    csstv_mode_t mode;
    const csstv::robot::ModeParams *params;
    const char *name;
    uint32_t expected_duration_ms;
};

/* Every Robot mode this build has enabled (see CMakeLists.txt). If a
 * mode is later disabled, its entry here should be removed too --
 * there's no way to reference a params struct that doesn't exist in
 * this build. */
const ModeCase kAllModes[] = {
    {CSSTV_MODE_ROBOT_BW8, &csstv::robot::kRobotBw8Params, "Robot BW8", 8830U},
    {CSSTV_MODE_ROBOT_BW12, &csstv::robot::kRobotBw12Params, "Robot BW12", 12910U},
    {CSSTV_MODE_ROBOT_BW24, &csstv::robot::kRobotBw24Params, "Robot BW24", 24910U},
    {CSSTV_MODE_ROBOT_BW36, &csstv::robot::kRobotBw36Params, "Robot BW36", 36910U},
    {CSSTV_MODE_ROBOT_C12, &csstv::robot::kRobotC12Params, "Robot C12", 12910U},
    {CSSTV_MODE_ROBOT_C24, &csstv::robot::kRobotC24Params, "Robot C24", 24910U},
    {CSSTV_MODE_ROBOT_C36, &csstv::robot::kRobotC36Params, "Robot C36", 36910U},
    {CSSTV_MODE_ROBOT_C72, &csstv::robot::kRobotC72Params, "Robot C72", 72910U},
};

constexpr uint32_t kSampleRate = 44100U;

/* Full encode-then-decode check for one mode: builds a solid-color
 * image of the mode's exact required dimensions, encodes it, feeds the
 * PCM through the decoder, and compares every output pixel to the
 * expected color. A solid image survives chroma subsampling exactly,
 * so any deviation indicates a timing or level-recovery bug. */
void verify_mode(const ModeCase &mc)
{
    std::printf(" -- %s (mode 0x%04X, %ux%u, vis=%u) --\n", mc.name,
                static_cast<unsigned>(mc.mode), mc.params->width, mc.params->height,
                mc.params->vis_code);

    const RGB color{220.0, 60.0, 30.0};

    std::vector<uint8_t> pixels(static_cast<size_t>(mc.params->width) * mc.params->height * 3U);
    for (size_t i = 0U; i < pixels.size(); i += 3U)
    {
        pixels[i + 0U] = static_cast<uint8_t>(color.r);
        pixels[i + 1U] = static_cast<uint8_t>(color.g);
        pixels[i + 2U] = static_cast<uint8_t>(color.b);
    }

    csstv_image_t img{};
    img.data = pixels.data();
    img.width = mc.params->width;
    img.height = mc.params->height;
    img.stride = 0U;
    img.format = CSSTV_PIXEL_RGB888;

    csstv_mode_info_t info{};
    CHECK(csstv_mode_get_info(mc.mode, &info) == CSSTV_OK);
    CHECK(info.width == mc.params->width);
    CHECK(info.height == mc.params->height);
    CHECK(std::abs(static_cast<double>(info.duration_ms) -
                   static_cast<double>(mc.expected_duration_ms)) < 2.0);

    std::vector<csstv_sample_t> pcm;
    const bool encoded_ok = pd_test::encode_fully(mc.mode, img, kSampleRate, pcm);
    CHECK(encoded_ok);
    if (!encoded_ok)
    {
        return;
    }

    const double actual_ms = 1000.0 * static_cast<double>(pcm.size()) / static_cast<double>(kSampleRate);
    CHECK(std::abs(actual_ms - static_cast<double>(mc.expected_duration_ms)) < 10.0);

    /* Decode the PCM back through the public decoder API. */
    std::vector<uint8_t> out_pixels(static_cast<size_t>(mc.params->width) * mc.params->height * 3U, 0U);
    csstv_image_t out_img{};
    out_img.data = out_pixels.data();
    out_img.width = mc.params->width;
    out_img.height = mc.params->height;
    out_img.stride = 0U;
    out_img.format = CSSTV_PIXEL_RGB888;

    csstv_decoder_t dec{};
    CHECK(csstv_decoder_init(&dec, mc.mode, kSampleRate) == CSSTV_OK);
    CHECK(csstv_decoder_set_image(&dec, &out_img) == CSSTV_OK);

    size_t offset = 0U;
    std::vector<csstv_sample_t> chunk(16384U);
    while (!csstv_decoder_finished(&dec) && offset < pcm.size())
    {
        const size_t remaining = pcm.size() - offset;
        const size_t n = (remaining < chunk.size()) ? remaining : chunk.size();
        std::copy(pcm.begin() + static_cast<long>(offset),
                  pcm.begin() + static_cast<long>(offset + n), chunk.begin());
        size_t consumed = 0U;
        const csstv_status_t st = csstv_decoder_write(&dec, chunk.data(), n, &consumed);
        CHECK(st == CSSTV_OK);
        if (st != CSSTV_OK || consumed == 0U)
        {
            break;
        }
        offset += consumed;
    }

    CHECK(csstv_decoder_finished(&dec));

    /* Expected output: solid color round-trips through YCbCr (or
     * luma-only for B&W modes). The FM demodulator's per-pixel
     * estimate carries a few levels of ripple (same as the PD
     * decoder), so -- like the PD round-trip tests -- we check the
     * mean absolute error rather than a per-pixel bound. */
    const double expected_y = pd_test::expected_luma(color);
    double sum_err = 0.0;
    double max_err = 0.0;
    size_t bad_pixels = 0U;
    const size_t pixel_count = static_cast<size_t>(mc.params->width) * mc.params->height;
    for (size_t i = 0U; i < out_pixels.size(); i += 3U)
    {
        double er = 0.0, eg = 0.0, eb = 0.0;
        if (mc.params->color)
        {
            er = std::abs(static_cast<double>(out_pixels[i + 0U]) - color.r);
            eg = std::abs(static_cast<double>(out_pixels[i + 1U]) - color.g);
            eb = std::abs(static_cast<double>(out_pixels[i + 2U]) - color.b);
        }
        else
        {
            const double gray = static_cast<double>(out_pixels[i + 0U]);
            er = std::abs(gray - expected_y);
            eg = er;
            eb = er;
        }
        const double err = (er > eg) ? ((er > eb) ? er : eb) : ((eg > eb) ? eg : eb);
        sum_err += er + eg + eb;
        if (err > max_err)
        {
            max_err = err;
        }
        if (err > 32.0)
        {
            ++bad_pixels;
        }
    }

    const double mae = sum_err / (3.0 * static_cast<double>(pixel_count));
    CHECK(mae < 20.0);
    /* Guard against gross structural failures (misaligned chroma,
     * swapped lines): at most 2% of pixels may be badly wrong. */
    CHECK(bad_pixels * 50U <= pixel_count);
    std::printf("    mae=%.2f max=%.1f bad px %zu/%zu, dur=%.0fms/%ums\n",
                mae, max_err, bad_pixels, pixel_count, actual_ms, info.duration_ms);

    csstv_decoder_deinit(&dec);
}

void test_all_robot_modes()
{
    for (const ModeCase &mc : kAllModes)
    {
        verify_mode(mc);
    }
}

} /* namespace */

void run_robot_all_modes_tests()
{
    RUN_TEST(test_all_robot_modes);
}
