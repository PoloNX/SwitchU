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
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".webp"
        || ext == ".ico";
}

std::uint16_t readU16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t readU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0])
        | (static_cast<std::uint32_t>(p[1]) << 8)
        | (static_cast<std::uint32_t>(p[2]) << 16)
        | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::int32_t readI32(const std::uint8_t* p) {
    return static_cast<std::int32_t>(readU32(p));
}

struct IcoFrame {
    int width = 0;
    int height = 0;
    int bitCount = 0;
    std::uint32_t bytes = 0;
    std::uint32_t offset = 0;
};

bool parseIcoFrames(const std::uint8_t* bytes, std::size_t size,
                    std::vector<IcoFrame>& frames) {
    frames.clear();
    if (!bytes || size < 6)
        return false;
    if (readU16(bytes) != 0 || readU16(bytes + 2) != 1)
        return false;
    const int count = static_cast<int>(readU16(bytes + 4));
    if (count <= 0 || count > 256)
        return false;
    const std::size_t dirBytes = 6u + static_cast<std::size_t>(count) * 16u;
    if (size < dirBytes)
        return false;
    frames.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const std::uint8_t* e = bytes + 6 + i * 16;
        IcoFrame frame;
        frame.width = e[0] ? e[0] : 256;
        frame.height = e[1] ? e[1] : 256;
        frame.bitCount = static_cast<int>(readU16(e + 6));
        frame.bytes = readU32(e + 8);
        frame.offset = readU32(e + 12);
        if (frame.width <= 0 || frame.height <= 0 || frame.bytes == 0)
            continue;
        if (frame.offset < dirBytes)
            continue;
        if (static_cast<std::uint64_t>(frame.offset) + frame.bytes > size)
            continue;
        frames.push_back(frame);
    }
    return !frames.empty();
}

const IcoFrame* largestIcoFrame(const std::vector<IcoFrame>& frames) {
    const IcoFrame* best = nullptr;
    for (const auto& frame : frames) {
        if (!best) {
            best = &frame;
            continue;
        }
        const long long area = static_cast<long long>(frame.width) * frame.height;
        const long long bestArea = static_cast<long long>(best->width) * best->height;
        if (area > bestArea
            || (area == bestArea && frame.bitCount > best->bitCount))
            best = &frame;
    }
    return best;
}

bool icoPngPayload(const std::uint8_t* payload, std::uint32_t bytes) {
    static constexpr std::uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return payload && bytes >= 8 && std::memcmp(payload, kPng, 8) == 0;
}

bool decodeIcoBmp(const std::uint8_t* payload, std::uint32_t bytes,
                  int expectW, int expectH,
                  std::vector<std::uint8_t>& rgba, int& width, int& height) {
    if (!payload || bytes < 40)
        return false;
    const std::uint32_t headerSize = readU32(payload);
    if (headerSize < 40 || headerSize > bytes)
        return false;
    const int bmpW = readI32(payload + 4);
    const int bmpH = readI32(payload + 8);
    const int bitCount = static_cast<int>(readU16(payload + 14));
    const std::uint32_t compression = readU32(payload + 16);
    const std::uint32_t clrUsed = readU32(payload + 32);
    if (bmpW <= 0 || bmpH == 0 || compression != 0)
        return false;
    const int xorH = bmpH < 0 ? -bmpH : bmpH;
    const bool doubled = xorH == expectH * 2;
    const int imgH = doubled ? expectH : xorH;
    if (bmpW != expectW || imgH != expectH)
        return false;
    if (bitCount != 1 && bitCount != 4 && bitCount != 8
        && bitCount != 24 && bitCount != 32)
        return false;

    int paletteCount = 0;
    if (bitCount <= 8)
        paletteCount = clrUsed ? static_cast<int>(clrUsed) : (1 << bitCount);
    const std::size_t paletteBytes = static_cast<std::size_t>(paletteCount) * 4u;
    const std::size_t xorStride = static_cast<std::size_t>(((bmpW * bitCount + 31) / 32) * 4);
    const std::size_t xorBytes = xorStride * static_cast<std::size_t>(imgH);
    const std::size_t andStride = static_cast<std::size_t>(((bmpW + 31) / 32) * 4);
    const std::size_t andBytes = doubled
        ? andStride * static_cast<std::size_t>(imgH) : 0;
    const std::size_t pixelOff = headerSize + paletteBytes;
    if (pixelOff + xorBytes > bytes)
        return false;
    const bool haveAnd = doubled && pixelOff + xorBytes + andBytes <= bytes;

    rgba.assign(static_cast<std::size_t>(bmpW) * imgH * 4u, 0);
    const std::uint8_t* palette = payload + headerSize;
    const std::uint8_t* xorBits = payload + pixelOff;
    const std::uint8_t* andBits = haveAnd ? xorBits + xorBytes : nullptr;
    const bool bottomUp = bmpH > 0;
    bool anyAlpha = false;

    auto paletteColor = [&](int index, std::uint8_t* dst) {
        if (index < 0 || index >= paletteCount) {
            dst[0] = dst[1] = dst[2] = 0;
            dst[3] = 255;
            return;
        }
        const std::uint8_t* c = palette + index * 4;
        dst[0] = c[2];
        dst[1] = c[1];
        dst[2] = c[0];
        dst[3] = 255;
    };

    for (int y = 0; y < imgH; ++y) {
        const int srcY = bottomUp ? (imgH - 1 - y) : y;
        const std::uint8_t* row = xorBits + static_cast<std::size_t>(srcY) * xorStride;
        for (int x = 0; x < bmpW; ++x) {
            std::uint8_t* dst = rgba.data()
                + (static_cast<std::size_t>(y) * bmpW + x) * 4u;
            if (bitCount == 32) {
                const std::uint8_t* px = row + x * 4;
                dst[0] = px[2];
                dst[1] = px[1];
                dst[2] = px[0];
                dst[3] = px[3];
                if (px[3] != 0)
                    anyAlpha = true;
            } else if (bitCount == 24) {
                const std::uint8_t* px = row + x * 3;
                dst[0] = px[2];
                dst[1] = px[1];
                dst[2] = px[0];
                dst[3] = 255;
            } else if (bitCount == 8) {
                paletteColor(row[x], dst);
            } else if (bitCount == 4) {
                const int packed = row[x / 2];
                paletteColor((x & 1) ? (packed & 0x0F) : (packed >> 4), dst);
            } else {
                const int bit = 7 - (x & 7);
                paletteColor((row[x / 8] >> bit) & 1, dst);
            }
        }
    }

    if (andBits && (bitCount != 32 || !anyAlpha)) {
        for (int y = 0; y < imgH; ++y) {
            const int srcY = bottomUp ? (imgH - 1 - y) : y;
            const std::uint8_t* row = andBits + static_cast<std::size_t>(srcY) * andStride;
            for (int x = 0; x < bmpW; ++x) {
                const int bit = 7 - (x & 7);
                if ((row[x / 8] >> bit) & 1) {
                    std::uint8_t* dst = rgba.data()
                        + (static_cast<std::size_t>(y) * bmpW + x) * 4u;
                    dst[3] = 0;
                }
            }
        }
    }

    width = bmpW;
    height = imgH;
    return true;
}

bool decodeIcoRgba(const std::vector<std::uint8_t>& bytes,
                   std::vector<std::uint8_t>& rgba, int& width, int& height) {
    rgba.clear();
    width = height = 0;
    std::vector<IcoFrame> frames;
    if (!parseIcoFrames(bytes.data(), bytes.size(), frames))
        return false;
    const IcoFrame* frame = largestIcoFrame(frames);
    if (!frame)
        return false;
    const std::uint8_t* payload = bytes.data() + frame->offset;
    if (icoPngPayload(payload, frame->bytes)) {
        int w = 0;
        int h = 0;
        std::uint8_t* pixels = nxui::image::decodeMemory(
            payload, frame->bytes, 0, w, h);
        if (!pixels)
            return false;
        width = w;
        height = h;
        rgba.assign(pixels, pixels + static_cast<std::size_t>(w) * h * 4u);
        std::free(pixels);
        return !rgba.empty();
    }
    return decodeIcoBmp(payload, frame->bytes, frame->width, frame->height,
                        rgba, width, height);
}

void shrinkRgba(std::vector<std::uint8_t>& rgba, int& width, int& height, int maxSide) {
    if (maxSide <= 0 || rgba.empty() || (width <= maxSide && height <= maxSide))
        return;
    const float scale = std::min(static_cast<float>(maxSide) / width,
                                 static_cast<float>(maxSide) / height);
    const int dw = std::max(1, static_cast<int>(width * scale));
    const int dh = std::max(1, static_cast<int>(height * scale));
    std::vector<std::uint8_t> scaled(static_cast<std::size_t>(dw) * dh * 4u);
    for (int y = 0; y < dh; ++y) {
        const int sy = y * height / dh;
        for (int x = 0; x < dw; ++x) {
            const int sx = x * width / dw;
            std::memcpy(scaled.data() + (static_cast<std::size_t>(y) * dw + x) * 4u,
                        rgba.data() + (static_cast<std::size_t>(sy) * width + sx) * 4u,
                        4);
        }
    }
    rgba.swap(scaled);
    width = dw;
    height = dh;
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
    if (format == LocalImageFormat::Ico) {
        std::vector<IcoFrame> frames;
        if (!parseIcoFrames(bytes.data(), bytes.size(), frames))
            return false;
        const IcoFrame* frame = largestIcoFrame(frames);
        if (!frame)
            return false;
        width = frame->width;
        height = frame->height;
        return true;
    }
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
    if (size >= 6 && bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 1 && bytes[3] == 0
        && (bytes[4] != 0 || bytes[5] != 0))
        return LocalImageFormat::Ico;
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
        result.error = "Use a JPG, PNG, WebP or ICO file.";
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
        result.error = "Not a valid JPG, PNG, WebP or ICO image.";
        return result;
    }
    const bool extJpeg = ext == ".jpg" || ext == ".jpeg";
    if ((extJpeg && result.format != LocalImageFormat::Jpeg)
        || (ext == ".png" && result.format != LocalImageFormat::Png)
        || (ext == ".webp" && result.format != LocalImageFormat::Webp)
        || (ext == ".ico" && result.format != LocalImageFormat::Ico)) {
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
    if (check.format != LocalImageFormat::Webp
        && check.format != LocalImageFormat::Ico) {
        out = std::move(bytes);
        return true;
    }
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    if (check.format == LocalImageFormat::Webp) {
        std::uint8_t* decoded = WebPDecodeRGBA(bytes.data(), bytes.size(), &width, &height);
        if (!decoded) {
            error = "WebP could not be decoded.";
            return false;
        }
        rgba.assign(decoded, decoded + static_cast<std::size_t>(width) * height * 4u);
        WebPFree(decoded);
    } else if (!decodeIcoRgba(bytes, rgba, width, height)) {
        error = "ICO could not be decoded.";
        return false;
    }
    if (!dimensionsAllowed(width, height) || rgba.empty()) {
        error = check.format == LocalImageFormat::Ico
            ? "ICO could not be decoded."
            : "WebP could not be decoded.";
        return false;
    }
    out.clear();
    const int ok = stbi_write_png_to_func(appendBytes, &out, width, height, 4,
                                          rgba.data(), width * 4);
    if (!ok || out.empty()) {
        error = check.format == LocalImageFormat::Ico
            ? "ICO could not be converted."
            : "WebP could not be converted.";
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
    if (format == LocalImageFormat::Ico) {
        if (!decodeIcoRgba(bytes, rgba, width, height))
            return false;
        if (!dimensionsAllowed(width, height))
            return false;
        shrinkRgba(rgba, width, height, maxSide);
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
