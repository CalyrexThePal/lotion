#include "win32_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>

namespace lotion {

namespace {

// Explicit COM IIDs so we do not depend on MSVC-only __uuidof or extra UUID link libs.
constexpr GUID kIID_ID2D1Factory = {
    0x06152247, 0x6f50, 0x465a, {0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07}
};

constexpr GUID kIID_IDWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}
};

template <typename T>
inline void safe_release(T*& ptr) noexcept {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

inline uint32_t pack_rgba(Color c) noexcept {
    return (static_cast<uint32_t>(c.r) << 24) |
           (static_cast<uint32_t>(c.g) << 16) |
           (static_cast<uint32_t>(c.b) << 8) |
           static_cast<uint32_t>(c.a);
}

inline D2D1_COLOR_F to_d2d_color(Color c) noexcept {
    D2D1_COLOR_F out{};
    out.r = c.rf();
    out.g = c.gf();
    out.b = c.bf();
    out.a = c.af();
    return out;
}

inline D2D1_RECT_F to_d2d_rect(Rect r) noexcept {
    D2D1_RECT_F out{};
    out.left = r.x;
    out.top = r.y;
    out.right = r.x + r.width;
    out.bottom = r.y + r.height;
    return out;
}

inline D2D1_POINT_2F to_d2d_point(Point p) noexcept {
    D2D1_POINT_2F out{};
    out.x = p.x;
    out.y = p.y;
    return out;
}

inline DWRITE_FONT_WEIGHT style_to_weight(FontRole role, FontStyle style) noexcept {
    if (role == FontRole::Bold || style == FontStyle::Bold || style == FontStyle::BoldItalic) {
        return DWRITE_FONT_WEIGHT_SEMI_BOLD;
    }
    return DWRITE_FONT_WEIGHT_NORMAL;
}

inline DWRITE_FONT_STYLE style_to_dwrite_style(FontStyle style) noexcept {
    if (style == FontStyle::Italic || style == FontStyle::BoldItalic) {
        return DWRITE_FONT_STYLE_ITALIC;
    }
    return DWRITE_FONT_STYLE_NORMAL;
}

std::wstring utf8_to_utf16(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

// Convert UTF-8 string to UTF-16 while recording a byte_offset -> utf16_index mapping
// of size utf8.size() + 1. Used for exact DirectWrite TextRun range mapping.
void utf8_to_utf16_with_map(std::string_view utf8,
                            std::wstring& out_u16,
                            std::vector<uint32_t>& byte_to_u16) {
    out_u16.clear();
    out_u16.reserve(utf8.size());
    byte_to_u16.resize(utf8.size() + 1);

    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n) {
        const uint32_t u16_pos = static_cast<uint32_t>(out_u16.size());
        const uint8_t b0 = static_cast<uint8_t>(utf8[i]);

        uint32_t cp = 0xFFFDu;
        size_t seq_len = 1;

        if (b0 < 0x80u) {
            cp = b0;
            seq_len = 1;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n) {
            const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
                seq_len = 2;
            }
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n) {
            const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                seq_len = 3;
            }
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n) {
            const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
            const uint8_t b3 = static_cast<uint8_t>(utf8[i + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) |
                     ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
                seq_len = 4;
            }
        }

        for (size_t k = 0; k < seq_len; ++k) {
            byte_to_u16[i + k] = u16_pos;
        }

        if (cp <= 0xFFFFu) {
            out_u16.push_back(static_cast<wchar_t>(cp));
        } else if (cp <= 0x10FFFFu) {
            cp -= 0x10000u;
            out_u16.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
            out_u16.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
        } else {
            out_u16.push_back(static_cast<wchar_t>(0xFFFDu));
        }

        i += seq_len;
    }

    byte_to_u16[n] = static_cast<uint32_t>(out_u16.size());
}

// --- Self-contained lossless PNG & BMP writers (zero external dependencies) ---

uint32_t crc32_compute(const uint8_t* data, size_t len) noexcept {
    static uint32_t table[256];
    static bool initialized = false;
    if (!initialized) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[n] = c;
        }
        initialized = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

void append_be32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void append_png_chunk(std::vector<uint8_t>& out,
                      const char type[4],
                      const uint8_t* payload,
                      size_t len) {
    append_be32(out, static_cast<uint32_t>(len));
    const size_t type_offset = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0 && payload) {
        out.insert(out.end(), payload, payload + len);
    }
    const uint32_t crc = crc32_compute(out.data() + type_offset, 4 + len);
    append_be32(out, crc);
}

bool write_bgra_as_png(const std::wstring& wpath,
                       const uint8_t* bgra,
                       uint32_t width,
                       uint32_t height) {
    if (!bgra || width == 0 || height == 0) {
        return false;
    }

    // Build raw scanlines: filter byte (0 = None) + RGBA pixels
    const size_t row_bytes = 1 + static_cast<size_t>(width) * 4;
    std::vector<uint8_t> raw(row_bytes * height);
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t* dst = raw.data() + static_cast<size_t>(y) * row_bytes;
        const uint8_t* src = bgra + static_cast<size_t>(y) * width * 4;
        dst[0] = 0; // Filter type: None
        for (uint32_t x = 0; x < width; ++x) {
            dst[1 + x * 4 + 0] = src[x * 4 + 2]; // R
            dst[1 + x * 4 + 1] = src[x * 4 + 1]; // G
            dst[1 + x * 4 + 2] = src[x * 4 + 0]; // B
            dst[1 + x * 4 + 3] = 255;            // Opaque alpha
        }
    }

    // Wrap raw scanlines in valid RFC 1950 zlib stream with stored DEFLATE blocks (RFC 1951).
    std::vector<uint8_t> zlib_data;
    zlib_data.reserve(raw.size() + (raw.size() / 65535 + 1) * 5 + 6);
    zlib_data.push_back(0x78); // CMF: deflate, 32K window
    zlib_data.push_back(0x01); // FLG: no dict, check bits

    uint32_t s1 = 1;
    uint32_t s2 = 0;
    size_t offset = 0;
    while (offset < raw.size()) {
        const size_t remaining = raw.size() - offset;
        const uint16_t chunk_len = static_cast<uint16_t>(std::min<size_t>(remaining, 65535));
        const bool is_final = (offset + chunk_len == raw.size());
        zlib_data.push_back(is_final ? 0x01u : 0x00u);
        zlib_data.push_back(static_cast<uint8_t>(chunk_len & 0xFFu));
        zlib_data.push_back(static_cast<uint8_t>((chunk_len >> 8) & 0xFFu));
        const uint16_t nlen = static_cast<uint16_t>(~chunk_len);
        zlib_data.push_back(static_cast<uint8_t>(nlen & 0xFFu));
        zlib_data.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFFu));

        const uint8_t* ptr = raw.data() + offset;
        zlib_data.insert(zlib_data.end(), ptr, ptr + chunk_len);
        for (uint16_t i = 0; i < chunk_len; ++i) {
            s1 = (s1 + ptr[i]) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
        offset += chunk_len;
    }
    const uint32_t adler32 = (s2 << 16) | s1;
    append_be32(zlib_data, adler32);

    std::vector<uint8_t> png;
    static constexpr uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    append_be32(ihdr, width);
    append_be32(ihdr, height);
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // RGBA
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    append_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    append_png_chunk(png, "IDAT", zlib_data.data(), zlib_data.size());
    append_png_chunk(png, "IEND", nullptr, 0);

    HANDLE hFile = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(hFile, png.data(), static_cast<DWORD>(png.size()), &written, nullptr);
    CloseHandle(hFile);
    return ok && written == png.size();
}

bool write_bgra_as_bmp(const std::wstring& wpath,
                       const uint8_t* bgra,
                       uint32_t width,
                       uint32_t height) {
    if (!bgra || width == 0 || height == 0) {
        return false;
    }
    const uint32_t image_size = width * height * 4;
    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42; // 'BM'
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + image_size;

    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = static_cast<LONG>(width);
    bih.biHeight = -static_cast<LONG>(height); // top-down
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = image_size;

    HANDLE hFile = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    bool ok = WriteFile(hFile, &bfh, sizeof(bfh), &written, nullptr) &&
              WriteFile(hFile, &bih, sizeof(bih), &written, nullptr) &&
              WriteFile(hFile, bgra, image_size, &written, nullptr);
    CloseHandle(hFile);
    return ok;
}

bool ends_with_bmp_ci(std::string_view path) noexcept {
    if (path.size() < 4) {
        return false;
    }
    auto lower = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    const size_t n = path.size();
    return path[n - 4] == '.' &&
           lower(path[n - 3]) == 'b' &&
           lower(path[n - 2]) == 'm' &&
           lower(path[n - 1]) == 'p';
}

} // namespace

Win32Renderer::~Win32Renderer() {
    shutdown();
}

bool Win32Renderer::initialize(HWND hwnd,
                               uint32_t physical_width,
                               uint32_t physical_height,
                               float dpi_scale) {
    hwnd_ = hwnd;
    physical_width_ = std::max<uint32_t>(1, physical_width);
    physical_height_ = std::max<uint32_t>(1, physical_height);
    dpi_scale_ = std::max(0.5f, dpi_scale);

    D2D1_FACTORY_OPTIONS options{};
    options.debugLevel = D2D1_DEBUG_LEVEL_NONE;

    HRESULT hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        kIID_ID2D1Factory,
        &options,
        reinterpret_cast<void**>(&d2d_factory_));
    if (FAILED(hr) || !d2d_factory_) {
        return false;
    }

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        kIID_IDWriteFactory,
        reinterpret_cast<IUnknown**>(&dwrite_factory_));
    if (FAILED(hr) || !dwrite_factory_) {
        shutdown();
        return false;
    }

    resolve_font_families();
    rebuild_text_formats();
    return create_device_resources();
}

void Win32Renderer::shutdown() {
    discard_device_resources();
    for (auto& role_arr : text_formats_) {
        for (auto*& fmt : role_arr) {
            safe_release(fmt);
        }
    }
    safe_release(dwrite_factory_);
    safe_release(d2d_factory_);
    hwnd_ = nullptr;
}

void Win32Renderer::clear_brush_cache() {
    for (auto& [key, brush] : brush_cache_) {
        safe_release(brush);
    }
    brush_cache_.clear();
    brush_cache_owner_ = nullptr;
}

bool Win32Renderer::create_device_resources() {
    if (hwnd_target_) {
        return true;
    }
    if (!d2d_factory_ || !hwnd_) {
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES rt_props{};
    rt_props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    rt_props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rt_props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    rt_props.dpiX = 96.0f * dpi_scale_;
    rt_props.dpiY = 96.0f * dpi_scale_;
    rt_props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
    rt_props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props{};
    hwnd_props.hwnd = hwnd_;
    hwnd_props.pixelSize.width = physical_width_;
    hwnd_props.pixelSize.height = physical_height_;
    hwnd_props.presentOptions = D2D1_PRESENT_OPTIONS_NONE;

    HRESULT hr = d2d_factory_->CreateHwndRenderTarget(&rt_props, &hwnd_props, &hwnd_target_);
    if (FAILED(hr) || !hwnd_target_) {
        return false;
    }

    hwnd_target_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
    hwnd_target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    hwnd_target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    active_target_ = hwnd_target_;
    clear_brush_cache();
    brush_cache_owner_ = hwnd_target_;
    return true;
}

void Win32Renderer::discard_device_resources() {
    clear_brush_cache();
    active_target_ = nullptr;
    safe_release(hwnd_target_);
}

void Win32Renderer::resolve_font_families() {
    if (!dwrite_factory_) {
        return;
    }
    IDWriteFontCollection* collection = nullptr;
    if (FAILED(dwrite_factory_->GetSystemFontCollection(&collection, FALSE)) || !collection) {
        return;
    }

    auto pick_first_available = [&](std::initializer_list<const wchar_t*> candidates,
                                    const wchar_t* fallback) -> std::wstring {
        for (const wchar_t* name : candidates) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(collection->FindFamilyName(name, &index, &exists)) && exists) {
                return std::wstring(name);
            }
        }
        return std::wstring(fallback);
    };

    code_font_family_ = pick_first_available(
        {L"JetBrains Mono", L"Cascadia Code", L"Cascadia Mono", L"Consolas", L"Courier New"},
        L"Consolas");

    ui_font_family_ = pick_first_available(
        {L"Segoe UI Variable Text", L"Segoe UI Variable", L"Segoe UI", L"Arial"},
        L"Segoe UI");

    safe_release(collection);
}

void Win32Renderer::rebuild_text_formats() {
    if (!dwrite_factory_) {
        return;
    }

    for (auto& role_arr : text_formats_) {
        for (auto*& fmt : role_arr) {
            safe_release(fmt);
        }
    }

    const float code_size = std::clamp(14.0f * font_zoom_, 8.0f, 48.0f);
    const float ui_size = 13.0f;
    const float bold_size = 13.0f;
    const float minimap_size = std::clamp(3.0f * font_zoom_, 2.0f, 8.0f);

    const std::array<float, kRoleCount> role_sizes = {
        code_size, ui_size, bold_size, minimap_size
    };

    for (size_t r = 0; r < kRoleCount; ++r) {
        const FontRole role = static_cast<FontRole>(r);
        const bool is_mono = (role == FontRole::Code || role == FontRole::Minimap);
        const std::wstring& family = is_mono ? code_font_family_ : ui_font_family_;
        const float size = role_sizes[r];

        for (size_t s = 0; s < kStyleCount; ++s) {
            const FontStyle style = static_cast<FontStyle>(s);
            IDWriteTextFormat* fmt = nullptr;
            HRESULT hr = dwrite_factory_->CreateTextFormat(
                family.c_str(),
                nullptr,
                style_to_weight(role, style),
                style_to_dwrite_style(style),
                DWRITE_FONT_STRETCH_NORMAL,
                size,
                L"en-us",
                &fmt);
            if (SUCCEEDED(hr) && fmt) {
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                text_formats_[r][s] = fmt;
            }
        }

        // Compute accurate FontMetrics from DirectWrite layout measurements
        FontMetrics m{};
        m.font_size = size;
        m.ascent = size * 0.8f;
        m.descent = size * 0.25f;
        m.line_height = std::ceil(size * (is_mono ? 1.50f : 1.45f));
        m.char_advance = size * (is_mono ? 0.60f : 0.55f);

        if (IDWriteTextFormat* reg = text_formats_[r][0]) {
            const wchar_t* sample = L"MMMMMMMM";
            IDWriteTextLayout* layout = nullptr;
            if (SUCCEEDED(dwrite_factory_->CreateTextLayout(
                    sample, 8, reg, 10000.0f, 1000.0f, &layout)) && layout) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) {
                    m.char_advance = tm.widthIncludingTrailingWhitespace / 8.0f;
                    const float measured_h = tm.height;
                    if (role == FontRole::Code) {
                        m.line_height = std::ceil(std::max(measured_h * 1.18f, size * 1.48f));
                    } else if (role == FontRole::Minimap) {
                        m.line_height = std::max(2.5f, std::ceil(size * 1.15f));
                    } else {
                        m.line_height = std::ceil(std::max(measured_h * 1.15f, size * 1.40f));
                    }
                }
                DWRITE_LINE_METRICS lm{};
                UINT32 line_count = 0;
                if (SUCCEEDED(layout->GetLineMetrics(&lm, 1, &line_count)) && line_count >= 1) {
                    m.ascent = lm.baseline;
                    m.descent = std::max(1.0f, lm.height - lm.baseline);
                }
                safe_release(layout);
            }

            // Configure tab stop width to 4 monospace spaces
            if (is_mono && m.char_advance > 0.5f) {
                for (size_t s = 0; s < kStyleCount; ++s) {
                    if (text_formats_[r][s]) {
                        text_formats_[r][s]->SetIncrementalTabStop(m.char_advance * 4.0f);
                    }
                }
            }
        }

        metrics_[r] = m;
    }
}

ID2D1SolidColorBrush* Win32Renderer::get_brush(Color color) {
    if (!active_target_) {
        return nullptr;
    }
    if (brush_cache_owner_ != active_target_) {
        clear_brush_cache();
        brush_cache_owner_ = active_target_;
    }

    const uint32_t key = pack_rgba(color);
    auto it = brush_cache_.find(key);
    if (it != brush_cache_.end()) {
        return it->second;
    }

    ID2D1SolidColorBrush* brush = nullptr;
    const D2D1_COLOR_F d2d_color = to_d2d_color(color);
    if (SUCCEEDED(active_target_->CreateSolidColorBrush(&d2d_color, nullptr, &brush)) && brush) {
        brush_cache_.emplace(key, brush);
        return brush;
    }
    return nullptr;
}

IDWriteTextFormat* Win32Renderer::get_text_format(FontRole role, FontStyle style) const {
    const size_t r = static_cast<size_t>(role);
    const size_t s = static_cast<size_t>(style);
    if (r >= kRoleCount || s >= kStyleCount) {
        return text_formats_[0][0];
    }
    return text_formats_[r][s] ? text_formats_[r][s] : text_formats_[r][0];
}

void Win32Renderer::begin_frame(Color clear_color) {
    if (!active_target_) {
        if (!create_device_resources()) {
            return;
        }
    }
    clip_depth_ = 0;
    active_target_->BeginDraw();
    const D2D1_MATRIX_3X2_F identity = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    active_target_->SetTransform(&identity);
    const D2D1_COLOR_F cc = to_d2d_color(clear_color);
    active_target_->Clear(&cc);
    in_frame_ = true;
}

void Win32Renderer::end_frame() {
    if (!active_target_ || !in_frame_) {
        return;
    }
    while (clip_depth_ > 0) {
        active_target_->PopAxisAlignedClip();
        --clip_depth_;
    }
    const HRESULT hr = active_target_->EndDraw();
    in_frame_ = false;
    if (hr == D2DERR_RECREATE_TARGET && active_target_ == hwnd_target_) {
        discard_device_resources();
    }
}

void Win32Renderer::resize(uint32_t physical_width, uint32_t physical_height, float dpi_scale) {
    physical_width_ = std::max<uint32_t>(1, physical_width);
    physical_height_ = std::max<uint32_t>(1, physical_height);
    dpi_scale_ = std::max(0.5f, dpi_scale);

    if (hwnd_target_) {
        hwnd_target_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
        D2D1_SIZE_U px{};
        px.width = physical_width_;
        px.height = physical_height_;
        const HRESULT hr = hwnd_target_->Resize(&px);
        if (FAILED(hr)) {
            discard_device_resources();
        }
    }
}

Size Win32Renderer::viewport_size() const {
    return Size{
        static_cast<float>(physical_width_) / dpi_scale_,
        static_cast<float>(physical_height_) / dpi_scale_
    };
}

void Win32Renderer::set_font_zoom(float zoom_factor) {
    const float clamped = std::clamp(zoom_factor, 0.5f, 3.0f);
    if (std::fabs(clamped - font_zoom_) < 0.001f) {
        return;
    }
    font_zoom_ = clamped;
    rebuild_text_formats();
}

FontMetrics Win32Renderer::font_metrics(FontRole role) const {
    const size_t r = static_cast<size_t>(role);
    return (r < kRoleCount) ? metrics_[r] : metrics_[0];
}

float Win32Renderer::measure_text(std::string_view utf8, FontRole role, FontStyle style) const {
    if (utf8.empty() || !dwrite_factory_) {
        return 0.0f;
    }
    IDWriteTextFormat* fmt = get_text_format(role, style);
    if (!fmt) {
        return 0.0f;
    }
    const std::wstring wide = utf8_to_utf16(utf8);
    if (wide.empty()) {
        return 0.0f;
    }

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite_factory_->CreateTextLayout(
            wide.c_str(),
            static_cast<UINT32>(wide.size()),
            fmt,
            100000.0f,
            1000.0f,
            &layout)) || !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS tm{};
    float width = 0.0f;
    if (SUCCEEDED(layout->GetMetrics(&tm))) {
        width = tm.widthIncludingTrailingWhitespace;
    }
    safe_release(layout);
    return width;
}

void Win32Renderer::push_clip(Rect rect) {
    if (!active_target_ || !in_frame_) {
        return;
    }
    const D2D1_RECT_F clip = to_d2d_rect(rect);
    active_target_->PushAxisAlignedClip(&clip, D2D1_ANTIALIAS_MODE_ALIASED);
    ++clip_depth_;
}

void Win32Renderer::pop_clip() {
    if (!active_target_ || !in_frame_ || clip_depth_ <= 0) {
        return;
    }
    active_target_->PopAxisAlignedClip();
    --clip_depth_;
}

void Win32Renderer::draw_rect(Rect rect, Color color) {
    if (!active_target_ || !in_frame_ || rect.empty() || color.a == 0) {
        return;
    }
    ID2D1SolidColorBrush* brush = get_brush(color);
    if (!brush) {
        return;
    }
    const D2D1_RECT_F r = to_d2d_rect(rect);
    active_target_->FillRectangle(&r, brush);
}

void Win32Renderer::draw_rect_outline(Rect rect, Color color, float stroke_width) {
    if (!active_target_ || !in_frame_ || rect.empty() || color.a == 0 || stroke_width <= 0.0f) {
        return;
    }
    ID2D1SolidColorBrush* brush = get_brush(color);
    if (!brush) {
        return;
    }
    const float half = stroke_width * 0.5f;
    D2D1_RECT_F r{};
    r.left = rect.x + half;
    r.top = rect.y + half;
    r.right = std::max(r.left, rect.right() - half);
    r.bottom = std::max(r.top, rect.bottom() - half);
    active_target_->DrawRectangle(&r, brush, stroke_width, nullptr);
}

void Win32Renderer::draw_rounded_rect(Rect rect,
                                      float radius,
                                      Color fill_color,
                                      Color border_color,
                                      float border_width) {
    if (!active_target_ || !in_frame_ || rect.empty()) {
        return;
    }
    const float clamped_r = std::max(0.0f, std::min({radius, rect.width * 0.5f, rect.height * 0.5f}));

    if (fill_color.a > 0) {
        if (ID2D1SolidColorBrush* fill = get_brush(fill_color)) {
            D2D1_ROUNDED_RECT rr{};
            rr.rect = to_d2d_rect(rect);
            rr.radiusX = clamped_r;
            rr.radiusY = clamped_r;
            active_target_->FillRoundedRectangle(&rr, fill);
        }
    }

    if (border_color.a > 0 && border_width > 0.0f) {
        if (ID2D1SolidColorBrush* border = get_brush(border_color)) {
            const float half = border_width * 0.5f;
            D2D1_ROUNDED_RECT rr{};
            rr.rect.left = rect.x + half;
            rr.rect.top = rect.y + half;
            rr.rect.right = std::max(rr.rect.left, rect.right() - half);
            rr.rect.bottom = std::max(rr.rect.top, rect.bottom() - half);
            rr.radiusX = std::max(0.0f, clamped_r - half);
            rr.radiusY = std::max(0.0f, clamped_r - half);
            active_target_->DrawRoundedRectangle(&rr, border, border_width, nullptr);
        }
    }
}

void Win32Renderer::draw_line(Point a, Point b, Color color, float stroke_width) {
    if (!active_target_ || !in_frame_ || color.a == 0 || stroke_width <= 0.0f) {
        return;
    }
    ID2D1SolidColorBrush* brush = get_brush(color);
    if (!brush) {
        return;
    }
    active_target_->DrawLine(to_d2d_point(a), to_d2d_point(b), brush, stroke_width, nullptr);
}

void Win32Renderer::draw_text(std::string_view utf8,
                              Point origin,
                              Color color,
                              FontRole role,
                              FontStyle style) {
    if (!active_target_ || !in_frame_ || !dwrite_factory_ || utf8.empty() || color.a == 0) {
        return;
    }
    IDWriteTextFormat* fmt = get_text_format(role, style);
    ID2D1SolidColorBrush* brush = get_brush(color);
    if (!fmt || !brush) {
        return;
    }
    const std::wstring wide = utf8_to_utf16(utf8);
    if (wide.empty()) {
        return;
    }

    const FontMetrics m = font_metrics(role);
    D2D1_RECT_F layout_rect{};
    layout_rect.left = origin.x;
    layout_rect.top = origin.y;
    layout_rect.right = origin.x + 100000.0f;
    layout_rect.bottom = origin.y + m.line_height * 2.0f;

    active_target_->DrawText(
        wide.c_str(),
        static_cast<UINT32>(wide.size()),
        fmt,
        &layout_rect,
        brush,
        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT,
        DWRITE_MEASURING_MODE_NATURAL);
}

void Win32Renderer::draw_text_clipped(std::string_view utf8,
                                      Rect bounds,
                                      Color color,
                                      FontRole role,
                                      FontStyle style,
                                      TextAlign align) {
    if (!active_target_ || !in_frame_ || !dwrite_factory_ || utf8.empty() || bounds.empty() || color.a == 0) {
        return;
    }
    IDWriteTextFormat* fmt = get_text_format(role, style);
    ID2D1SolidColorBrush* brush = get_brush(color);
    if (!fmt || !brush) {
        return;
    }
    const std::wstring wide = utf8_to_utf16(utf8);
    if (wide.empty()) {
        return;
    }

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite_factory_->CreateTextLayout(
            wide.c_str(),
            static_cast<UINT32>(wide.size()),
            fmt,
            std::max(1.0f, bounds.width),
            std::max(1.0f, bounds.height),
            &layout)) || !layout) {
        return;
    }

    switch (align) {
        case TextAlign::Left:
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            break;
        case TextAlign::Center:
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        case TextAlign::Right:
            layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            break;
    }
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    layout->SetTrimming(&trimming, nullptr);

    push_clip(bounds);
    active_target_->DrawTextLayout(
        to_d2d_point(Point{bounds.x, bounds.y}),
        layout,
        brush,
        D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    pop_clip();

    safe_release(layout);
}

void Win32Renderer::draw_text_runs(std::string_view utf8,
                                   Point origin,
                                   const TextRun* runs,
                                   size_t run_count,
                                   FontRole role,
                                   Color fallback_color) {
    if (!active_target_ || !in_frame_ || !dwrite_factory_ || utf8.empty()) {
        return;
    }
    if (!runs || run_count == 0) {
        draw_text(utf8, origin, fallback_color, role, FontStyle::Regular);
        return;
    }

    IDWriteTextFormat* fmt = get_text_format(role, FontStyle::Regular);
    ID2D1SolidColorBrush* fallback_brush = get_brush(fallback_color);
    if (!fmt || !fallback_brush) {
        return;
    }

    std::wstring wide;
    std::vector<uint32_t> byte_to_u16;
    utf8_to_utf16_with_map(utf8, wide, byte_to_u16);
    if (wide.empty()) {
        return;
    }

    const FontMetrics m = font_metrics(role);
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite_factory_->CreateTextLayout(
            wide.c_str(),
            static_cast<UINT32>(wide.size()),
            fmt,
            100000.0f,
            m.line_height * 2.0f,
            &layout)) || !layout) {
        return;
    }

    const size_t n = utf8.size();
    for (size_t i = 0; i < run_count; ++i) {
        const TextRun& run = runs[i];
        if (run.length == 0 || run.start >= n) {
            continue;
        }
        const size_t b_start = run.start;
        const size_t b_end = std::min<size_t>(n, static_cast<size_t>(run.start) + run.length);
        const uint32_t u16_start = byte_to_u16[b_start];
        const uint32_t u16_end = byte_to_u16[b_end];
        if (u16_end <= u16_start) {
            continue;
        }

        DWRITE_TEXT_RANGE range{};
        range.startPosition = u16_start;
        range.length = u16_end - u16_start;

        if (ID2D1SolidColorBrush* run_brush = get_brush(run.color)) {
            layout->SetDrawingEffect(run_brush, range);
        }
        if (run.style == FontStyle::Bold || run.style == FontStyle::BoldItalic) {
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, range);
        }
        if (run.style == FontStyle::Italic || run.style == FontStyle::BoldItalic) {
            layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
        }
    }

    active_target_->DrawTextLayout(
        to_d2d_point(origin),
        layout,
        fallback_brush,
        D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);

    safe_release(layout);
}

bool Win32Renderer::render_to_dc(HDC hdc,
                                 uint32_t physical_width,
                                 uint32_t physical_height,
                                 const std::function<void(Renderer&)>& paint_cb) {
    if (!d2d_factory_ || !hdc || !paint_cb || physical_width == 0 || physical_height == 0) {
        return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES rt_props{};
    rt_props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    rt_props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rt_props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    rt_props.dpiX = 96.0f * dpi_scale_;
    rt_props.dpiY = 96.0f * dpi_scale_;
    rt_props.usage = D2D1_RENDER_TARGET_USAGE_NONE;
    rt_props.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;

    ID2D1DCRenderTarget* dc_target = nullptr;
    if (FAILED(d2d_factory_->CreateDCRenderTarget(&rt_props, &dc_target)) || !dc_target) {
        return false;
    }

    RECT rc{0, 0, static_cast<LONG>(physical_width), static_cast<LONG>(physical_height)};
    if (FAILED(dc_target->BindDC(hdc, &rc))) {
        safe_release(dc_target);
        return false;
    }

    dc_target->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
    dc_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    dc_target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Temporarily swap active render target & dimensions
    ID2D1RenderTarget* prev_target = active_target_;
    const uint32_t prev_w = physical_width_;
    const uint32_t prev_h = physical_height_;

    clear_brush_cache();
    active_target_ = dc_target;
    brush_cache_owner_ = dc_target;
    physical_width_ = physical_width;
    physical_height_ = physical_height;

    paint_cb(*this);

    clear_brush_cache();
    active_target_ = prev_target;
    brush_cache_owner_ = prev_target;
    physical_width_ = prev_w;
    physical_height_ = prev_h;

    safe_release(dc_target);
    return true;
}

bool Win32Renderer::capture_screenshot(const std::string& utf8_path,
                                       const std::function<void(Renderer&)>& paint_cb) {
    if (utf8_path.empty() || !paint_cb || physical_width_ == 0 || physical_height_ == 0) {
        return false;
    }

    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    ReleaseDC(nullptr, screen_dc);
    if (!mem_dc) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(physical_width_);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(physical_height_); // top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        DeleteDC(mem_dc);
        return false;
    }

    HGDIOBJ old_obj = SelectObject(mem_dc, dib);
    const bool rendered = render_to_dc(mem_dc, physical_width_, physical_height_, paint_cb);
    GdiFlush();

    bool saved = false;
    if (rendered) {
        const std::wstring wpath = utf8_to_utf16(utf8_path);
        const auto* bgra = static_cast<const uint8_t*>(bits);
        if (ends_with_bmp_ci(utf8_path)) {
            saved = write_bgra_as_bmp(wpath, bgra, physical_width_, physical_height_);
        } else {
            saved = write_bgra_as_png(wpath, bgra, physical_width_, physical_height_);
        }
    }

    SelectObject(mem_dc, old_obj);
    DeleteObject(dib);
    DeleteDC(mem_dc);
    return saved;
}

} // namespace lotion
