#include "ArtworkLocal.hpp"

#include "core/ChunkedIo.hpp"

#include <nxui/core/ImageDecode.hpp>
#include <nxui/third_party/stb/stb_image.h>
#include <nxui/third_party/stb/stb_image_write.h>

#include <webp/decode.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace steamgriddb::local {
namespace {

std::string lowerExtension(const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

bool allowedExtension(const std::string& ext) {
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".webp";
}

bool readAll(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const std::streamoff size = input.tellg();
    if (size <= 0 || static_cast<std::uint64_t>(size) > kLocalArtworkMaxBytes)
        return false;
    input.seekg(0);
    bytes.resize(static_cast<std::size_t>(size));
    return switchu::io::readChunked(input, bytes.data(), bytes.size());
}

bool readHeader(const std::string& path, std::uint8_t* out, std::size_t count,
                std::size_t& got) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    input.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(count));
    got = static_cast<std::size_t>(std::max<std::streamsize>(0, input.gcount()));
    return got > 0;
}

void appendBytes(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<std::uint8_t>*>(context);
    const auto* p = static_cast<const std::uint8_t*>(data);
    out->insert(out->end(), p, p + size);
}

bool dimensionsAllowed(int width, int height) {
    return width > 0 && height > 0
        && static_cast<long long>(width) * height
               <= static_cast<long long>(kLocalArtworkMaxWidth) * kLocalArtworkMaxHeight;
}

bool probeDimensions(const std::vector<std::uint8_t>& bytes, LocalImageFormat format,
                     int& width, int& height) {
    width = height = 0;
    if (format == LocalImageFormat::Webp)
        return WebPGetInfo(bytes.data(), bytes.size(), &width, &height) != 0;
    int channels = 0;
    return stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                 &width, &height, &channels) != 0;
}

} // namespace

LocalImageFormat sniffLocalImageFormat(const std::uint8_t* bytes, std::size_t size) {
    if (!bytes) return LocalImageFormat::Unknown;
    static constexpr std::uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (size >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF)
        return LocalImageFormat::Jpeg;
    if (size >= 8 && std::memcmp(bytes, kPng, 8) == 0)
        return LocalImageFormat::Png;
    if (size >= 12 && std::memcmp(bytes, "RIFF", 4) == 0
        && std::memcmp(bytes + 8, "WEBP", 4) == 0)
        return LocalImageFormat::Webp;
    return LocalImageFormat::Unknown;
}

LocalImageFormat sniffLocalImageFormat(const std::string& path) {
    std::uint8_t header[16]{};
    std::size_t got = 0;
    if (!readHeader(path, header, sizeof(header), got))
        return LocalImageFormat::Unknown;
    return sniffLocalImageFormat(header, got);
}

LocalValidation validateLocalArtworkFile(const std::string& path) {
    LocalValidation result;
    const std::string ext = lowerExtension(path);
    if (!allowedExtension(ext)) {
        result.error = "Use a JPG, PNG or WebP file.";
        return result;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        result.error = "File not found.";
        return result;
    }
    result.bytes = std::filesystem::file_size(path, ec);
    if (ec || result.bytes == 0) {
        result.error = "File is empty or unreadable.";
        return result;
    }
    if (result.bytes > kLocalArtworkMaxBytes) {
        result.error = "File is larger than 12 MiB.";
        return result;
    }
    result.format = sniffLocalImageFormat(path);
    if (result.format == LocalImageFormat::Unknown) {
        result.error = "Not a valid JPG, PNG or WebP image.";
        return result;
    }
    const bool extJpeg = ext == ".jpg" || ext == ".jpeg";
    if ((extJpeg && result.format != LocalImageFormat::Jpeg)
        || (ext == ".png" && result.format != LocalImageFormat::Png)
        || (ext == ".webp" && result.format != LocalImageFormat::Webp)) {
        result.error = "File extension does not match its contents.";
        return result;
    }
    std::vector<std::uint8_t> bytes;
    if (!readAll(path, bytes)) {
        result.error = "File could not be read.";
        return result;
    }
    if (!probeDimensions(bytes, result.format, result.width, result.height)) {
        result.error = "Image header is damaged.";
        return result;
    }
    if (!dimensionsAllowed(result.width, result.height)) {
        result.error = "Image is larger than 3840x2160.";
        return result;
    }
    result.ok = true;
    return result;
}

bool ensureLocalArtworkRoot() {
    return ensureLocalBrowseRoot(kLocalArtworkRoot);
}

bool ensureLocalBrowseRoot(const std::string& root) {
    if (root.empty())
        return false;
    std::error_code ec;
    if (std::filesystem::is_directory(root, ec))
        return true;
    return std::filesystem::create_directories(root, ec) && !ec;
}

std::vector<LocalEntry> listLocalArtworkEntries(const std::string& directory) {
    std::vector<LocalEntry> folders;
    std::vector<LocalEntry> files;
    std::error_code ec;
    const std::string root = directory.empty() ? std::string(kLocalArtworkRoot) : directory;
    if (!std::filesystem::is_directory(root, ec))
        return {};
    for (std::filesystem::directory_iterator it(root, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        const std::string name = it->path().filename().string();
        if (name.empty() || name.front() == '.')
            continue;
        LocalEntry entry;
        entry.name = name;
        entry.path = root + "/" + name;
        if (it->is_directory(entryEc)) {
            entry.isDirectory = true;
            folders.push_back(std::move(entry));
            continue;
        }
        if (!it->is_regular_file(entryEc))
            continue;
        if (!allowedExtension(lowerExtension(name)))
            continue;
        entry.isDirectory = false;
        files.push_back(std::move(entry));
    }
    auto byName = [](const LocalEntry& a, const LocalEntry& b) {
        return a.name < b.name;
    };
    std::sort(folders.begin(), folders.end(), byName);
    std::sort(files.begin(), files.end(), byName);
    folders.insert(folders.end(), files.begin(), files.end());
    return folders;
}

std::vector<std::string> listLocalArtworkFiles() {
    std::vector<std::string> files;
    for (const auto& entry : listLocalArtworkEntries(kLocalArtworkRoot)) {
        if (!entry.isDirectory)
            files.push_back(entry.path);
    }
    return files;
}

bool readLocalArtworkForStorage(const std::string& path, std::vector<std::uint8_t>& out,
                                std::string& error) {
    const LocalValidation check = validateLocalArtworkFile(path);
    if (!check.ok) {
        error = check.error;
        return false;
    }
    std::vector<std::uint8_t> bytes;
    if (!readAll(path, bytes)) {
        error = "File could not be read.";
        return false;
    }
    if (check.format != LocalImageFormat::Webp) {
        out = std::move(bytes);
        return true;
    }
    int width = 0;
    int height = 0;
    std::uint8_t* rgba = WebPDecodeRGBA(bytes.data(), bytes.size(), &width, &height);
    if (!rgba) {
        error = "WebP could not be decoded.";
        return false;
    }
    out.clear();
    const int ok = stbi_write_png_to_func(appendBytes, &out, width, height, 4, rgba,
                                          width * 4);
    WebPFree(rgba);
    if (!ok || out.empty()) {
        error = "WebP could not be converted.";
        return false;
    }
    return true;
}

bool decodeLocalThumbnail(const std::string& path, int maxSide,
                          std::vector<std::uint8_t>& rgba, int& width, int& height) {
    rgba.clear();
    width = height = 0;
    if (maxSide <= 0)
        maxSide = 180;
    std::vector<std::uint8_t> bytes;
    if (!readAll(path, bytes))
        return false;
    const LocalImageFormat format = sniffLocalImageFormat(bytes.data(), bytes.size());
    if (format == LocalImageFormat::Webp) {
        // Decode already scaled — full-res WebP then fitSide stalled the gallery.
        WebPBitstreamFeatures features{};
        if (WebPGetFeatures(bytes.data(), bytes.size(), &features) != VP8_STATUS_OK)
            return false;
        if (!dimensionsAllowed(features.width, features.height))
            return false;
        int dw = features.width;
        int dh = features.height;
        const int longSide = std::max(dw, dh);
        if (longSide > maxSide) {
            dw = std::max(1, features.width * maxSide / longSide);
            dh = std::max(1, features.height * maxSide / longSide);
        }
        WebPDecoderConfig config;
        if (!WebPInitDecoderConfig(&config))
            return false;
        config.options.use_scaling = 1;
        config.options.scaled_width = dw;
        config.options.scaled_height = dh;
        config.output.colorspace = MODE_RGBA;
        if (WebPDecode(bytes.data(), bytes.size(), &config) != VP8_STATUS_OK)
            return false;
        if (!config.output.u.RGBA.rgba || config.output.u.RGBA.size <= 0) {
            WebPFreeDecBuffer(&config.output);
            return false;
        }
        width = config.output.width;
        height = config.output.height;
        rgba.assign(config.output.u.RGBA.rgba,
                    config.output.u.RGBA.rgba
                        + static_cast<std::size_t>(width) * height * 4);
        WebPFreeDecBuffer(&config.output);
        return !rgba.empty();
    }
    if (format == LocalImageFormat::Unknown)
        return false;
    std::uint8_t* pixels =
        nxui::image::decodeMemory(bytes.data(), bytes.size(), maxSide, width, height);
    if (!pixels)
        return false;
    rgba.assign(pixels, pixels + static_cast<std::size_t>(width) * height * 4);
    std::free(pixels);
    return true;
}

} // namespace steamgriddb::local
