#include "splitter/cook/Cook.hpp"

#include <basisu_comp.h>

#include <algorithm>
#include <cmath>
#include <thread>

namespace splitter::cook {

namespace {

std::nullopt_t fail(std::string* error, const char* message) {
    if (error != nullptr) {
        *error = message;
    }
    return std::nullopt;
}

/// The nearest multiple of 4, but at least 4.
std::uint32_t wholeBlocks(double size) {
    return std::max(4u, static_cast<std::uint32_t>(std::lround(size / 4.0)) * 4u);
}

} // namespace

std::optional<std::vector<std::uint8_t>>
encodeTexture(const ImageData& image, const TextureSettings& settings, std::string* error) {
    if (image.width <= 0 || image.height <= 0 ||
        image.rgba.size() < textureBytes(TextureFormat::Rgba8, image.width, image.height)) {
        return fail(error, "the image has no pixels");
    }
    static const bool ready = basisu::basisu_encoder_init();
    if (!ready) {
        return fail(error, "the texture encoder failed to start");
    }

    const bool color = settings.usage == TextureUsage::Color;
    basisu::image pixels(image.rgba.data(), static_cast<std::uint32_t>(image.width),
                         static_cast<std::uint32_t>(image.height), 4);
    const int longest = std::max(image.width, image.height);
    const double scale = settings.maxSize > 0 && longest > settings.maxSize
                             ? static_cast<double>(settings.maxSize) / longest
                             : 1.0;
    const std::uint32_t width = wholeBlocks(image.width * scale);
    const std::uint32_t height = wholeBlocks(image.height * scale);
    if (width != pixels.get_width() || height != pixels.get_height()) {
        basisu::image resized(width, height);
        if (!basisu::image_resample(pixels, resized, color)) {
            return fail(error, "the image could not be resized");
        }
        pixels = std::move(resized);
    }

    basisu::job_pool jobs(std::max(1u, std::thread::hardware_concurrency()));
    basisu::basis_compressor_params params;
    if (settings.quality == TextureQuality::Small && settings.usage != TextureUsage::Normal) {
        constexpr int kEtc1sQuality = 90; // of 100; lower shows blocks on smooth gradients
        params.set_format_mode_and_quality_effort(basist::basis_tex_format::cETC1S, kEtc1sQuality);
    } else {
        params.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
        params.m_pack_uastc_ldr_4x4_flags = basisu::cPackUASTCLevelDefault;
        params.m_ktx2_uastc_supercompression = basist::KTX2_SS_ZSTANDARD;
        params.m_ktx2_zstd_supercompression_level = 18;
        if (color) {
            // Prefer blocks that repeat, which shrinks files by about 40% for a loss too
            // small to see. Lighting shows it sooner in normal maps, for less gain.
            params.m_rdo_uastc_ldr_4x4 = true;
            params.m_rdo_uastc_ldr_4x4_quality_scalar = 0.5f;
        }
    }
    params.set_srgb_options(color);
    params.m_source_images.push_back(pixels);
    params.m_create_ktx2_file = true;
    params.m_mip_gen = settings.mipmaps;
    params.m_mip_renormalize = settings.usage == TextureUsage::Normal;
    params.m_status_output = false;
    params.m_print_stats = false;
    params.m_compute_stats = false;
    params.m_pJob_pool = &jobs;
    params.m_multithreading = true;

    basisu::basis_compressor compressor;
    if (!compressor.init(params) || compressor.process() != basisu::basis_compressor::cECSuccess) {
        return fail(error, "the texture encoder failed");
    }
    const basisu::uint8_vec& file = compressor.get_output_ktx2_file();
    return std::vector<std::uint8_t>(file.begin(), file.end());
}

} // namespace splitter::cook
