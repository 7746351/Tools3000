// ─────────────────────────────────────────────────────────────────────────────
// LwPpocrEngine.cpp — lw.PPOCR.C 纯 C 运行时后端的动态加载与结果映射
//
// 版权声明: Copyright (c) 2026 Yy1 (yuan278501381) & Tools3000 contributors. GPL-3.0 License.
// ─────────────────────────────────────────────────────────────────────────────

#include "ocr/LwPpocrEngine.h"

#include "ocr/DeepOcrEngine.h"
#include "core/logger/Logger.h"
#include "core/utils/WinUtils.h"

#include "lw_infer.h"

#include <opencv2/imgproc.hpp>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string_view>

namespace tools3000::ocr {

namespace {

namespace fs = std::filesystem;

std::wstring envValue(const wchar_t* name) {
    wchar_t buffer[32768];
    constexpr DWORD kBufferChars = 32768;
    const DWORD length = GetEnvironmentVariableW(name, buffer, kBufferChars);
    if (length == 0 || length >= kBufferChars) {
        return {};
    }
    return std::wstring(buffer, length);
}

std::string toLowerAscii(std::string value) {
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return value;
}

std::string backendPreference() {
    const std::wstring raw = envValue(L"TOOLS3000_OCR_BACKEND");
    if (raw.empty()) {
        return {};
    }
    return toLowerAscii(tools3000::core::WinUtils::wstringToUtf8(raw));
}

bool hasModelFiles(const fs::path& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    return fs::is_regular_file(dir / L"det.lwm", ec) &&
           fs::is_regular_file(dir / L"cls.lwm", ec) &&
           fs::is_regular_file(dir / L"rec.lwm", ec) &&
           fs::is_regular_file(dir / L"ppocr_keys.txt", ec);
}

fs::path resolveModelDirectory() {
    std::vector<fs::path> candidates;
    const std::wstring envDir = envValue(L"TOOLS3000_LW_OCR_MODEL_DIR");
    if (!envDir.empty()) {
        candidates.emplace_back(envDir);
    }
    candidates.push_back(tools3000::core::WinUtils::getExeDirectory() / L"resources" / L"models" / L"ppocrv6-small-lw");
    candidates.push_back(tools3000::core::WinUtils::getExeDirectory() / L"models" / L"ocr" / L"ppocrv6-small-lw");
    candidates.push_back(tools3000::core::WinUtils::getExeDirectory() / L"models" / L"ppocrv6-small-lw");
    candidates.push_back(tools3000::core::WinUtils::getAppDataDirectory() / L"models" / L"ocr" / L"ppocrv6-small-lw");
    for (const auto& dir : candidates) {
        if (hasModelFiles(dir)) {
            return dir;
        }
    }
    return {};
}

fs::path resolveDllPath() {
    const std::wstring envDll = envValue(L"TOOLS3000_LW_OCR_DLL");
    if (!envDll.empty()) {
        std::error_code ec;
        if (fs::is_regular_file(envDll, ec)) {
            return fs::path(envDll);
        }
    }
    const fs::path exeDir = tools3000::core::WinUtils::getExeDirectory();
    const fs::path candidates[] = {
        exeDir / L"lw_ppocr_c.dll",
        exeDir / L"resources" / L"lw_ppocr_c.dll",
    };
    for (const auto& path : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(path, ec)) {
            return path;
        }
    }
    return {};
}

std::size_t utf8CodepointCount(std::string_view text) {
    std::size_t count = 0;
    for (const unsigned char c : text) {
        if ((c & 0xC0u) != 0x80u) {
            ++count;
        }
    }
    return count;
}

std::vector<cv::Rect> splitCharBoxes(std::string_view text, const cv::Rect& lineBox) {
    const std::size_t count = utf8CodepointCount(text);
    if (count == 0 || lineBox.width <= 0 || lineBox.height <= 0) {
        return {};
    }
    std::vector<cv::Rect> boxes;
    boxes.reserve(count);
    if (lineBox.height > lineBox.width) {
        for (std::size_t i = 0; i < count; ++i) {
            const int y0 = lineBox.y + static_cast<int>(lineBox.height * i / count);
            const int y1 = lineBox.y + static_cast<int>(lineBox.height * (i + 1) / count);
            boxes.emplace_back(lineBox.x, y0, lineBox.width, std::max(1, y1 - y0));
        }
    } else {
        for (std::size_t i = 0; i < count; ++i) {
            const int x0 = lineBox.x + static_cast<int>(lineBox.width * i / count);
            const int x1 = lineBox.x + static_cast<int>(lineBox.width * (i + 1) / count);
            boxes.emplace_back(x0, lineBox.y, std::max(1, x1 - x0), lineBox.height);
        }
    }
    return boxes;
}

} // namespace

struct LwPpocrEngine::Impl {
    using OptionsInitFn = void (*)(lw_ocr_options*);
    using ResultInitFn = void (*)(lw_ocr_result*);
    using ErrorInitFn = void (*)(lw_error*);
    using CreateFn = lw_status (*)(const char*, const char*, const char*, const char*,
                                   const lw_ocr_options*, lw_ocr**, lw_error*);
    using FreeFn = void (*)(lw_ocr*);
    using GetInfoFn = lw_status (*)(const lw_ocr*, lw_ocr_info*);
    using InfoInitFn = void (*)(lw_ocr_info*);
    using RunFn = lw_status (*)(lw_ocr*, const uint8_t*, uint64_t, uint32_t, uint32_t, uint32_t,
                                lw_ocr_line*, uint32_t, char*, uint64_t, lw_ocr_result*, lw_error*);
    using StatusStringFn = const char* (*)(lw_status);

    HMODULE module = nullptr;
    lw_ocr* ocr = nullptr;
    fs::path dllPath;
    fs::path modelDir;
    OptionsInitFn optionsInit = nullptr;
    ResultInitFn resultInit = nullptr;
    ErrorInitFn errorInit = nullptr;
    CreateFn create = nullptr;
    FreeFn freeOcr = nullptr;
    GetInfoFn getInfo = nullptr;
    InfoInitFn infoInit = nullptr;
    RunFn run = nullptr;
    StatusStringFn statusString = nullptr;

    template <typename T>
    bool loadSymbol(T& target, const char* name) {
        target = reinterpret_cast<T>(GetProcAddress(module, name));
        return target != nullptr;
    }

    bool ensureLoaded() {
        if (ocr) return true;
        dllPath = resolveDllPath();
        modelDir = resolveModelDirectory();
        if (dllPath.empty() || modelDir.empty()) {
            return false;
        }
        module = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!module) {
            LOG_WARN("LwPpocr: LoadLibrary failed for '{}' (error={})",
                     tools3000::core::WinUtils::pathToUtf8(dllPath), GetLastError());
            return false;
        }
        const bool symbolsOk =
            loadSymbol(optionsInit, "lw_ocr_options_init") &&
            loadSymbol(resultInit, "lw_ocr_result_init") &&
            loadSymbol(errorInit, "lw_error_init") &&
            loadSymbol(create, "lw_ocr_create") &&
            loadSymbol(freeOcr, "lw_ocr_free") &&
            loadSymbol(getInfo, "lw_ocr_get_info") &&
            loadSymbol(infoInit, "lw_ocr_info_init") &&
            loadSymbol(run, "lw_ocr_run_bgr_u8") &&
            loadSymbol(statusString, "lw_status_string");
        if (!symbolsOk) {
            LOG_WARN("LwPpocr: required exports missing in '{}'", tools3000::core::WinUtils::pathToUtf8(dllPath));
            FreeLibrary(module);
            module = nullptr;
            return false;
        }

        lw_ocr_options options;
        optionsInit(&options);
        options.use_direction_classification = 1u;
        options.classifier_threshold = 0.7f;
        options.worker_count = 0u;
        options.detector.limit_side_length = 960u;
        options.recognizer.target_width = 3200u;

        lw_error error;
        errorInit(&error);
        lw_ocr* created = nullptr;
        const lw_status status = create(
            tools3000::core::WinUtils::pathToUtf8(modelDir / L"det.lwm").c_str(),
            tools3000::core::WinUtils::pathToUtf8(modelDir / L"cls.lwm").c_str(),
            tools3000::core::WinUtils::pathToUtf8(modelDir / L"rec.lwm").c_str(),
            tools3000::core::WinUtils::pathToUtf8(modelDir / L"ppocr_keys.txt").c_str(),
            &options, &created, &error);
        if (status != LW_STATUS_OK || !created) {
            LOG_WARN("LwPpocr: lw_ocr_create failed: {} {}", statusString ? statusString(status) : "?", error.message);
            FreeLibrary(module);
            module = nullptr;
            return false;
        }
        ocr = created;
        LOG_INFO("LwPpocr: backend ready (dll='{}', models='{}')",
                 tools3000::core::WinUtils::pathToUtf8(dllPath),
                 tools3000::core::WinUtils::pathToUtf8(modelDir));
        return true;
    }

    void unload() {
        if (ocr && freeOcr) {
            freeOcr(ocr);
        }
        ocr = nullptr;
        if (module) {
            FreeLibrary(module);
            module = nullptr;
        }
    }
};

LwPpocrEngine& LwPpocrEngine::instance() {
    static LwPpocrEngine engine;
    return engine;
}

LwPpocrEngine::LwPpocrEngine() : m_impl(std::make_unique<Impl>()) {}

LwPpocrEngine::~LwPpocrEngine() {
    shutdown();
}

bool LwPpocrEngine::isRunnable() const {
    return !resolveDllPath().empty() && !resolveModelDirectory().empty();
}

bool LwPpocrEngine::shouldUse(bool deepEngineInstalled) const {
    const std::string preference = backendPreference();
    if (preference == "lw" || preference == "lwppocr" || preference == "lw_ppocr" || preference == "ppocr_lw") {
        return isRunnable();
    }
    if (!preference.empty()) {
        return false;
    }
    return !deepEngineInstalled && isRunnable();
}

bool LwPpocrEngine::extractText(const cv::Mat& bgr, std::vector<OcrResult>& out, DeepOcrRunStats& stats) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (bgr.empty() || bgr.type() != CV_8UC3) {
        return false;
    }
    if (!m_impl->ensureLoaded()) {
        return false;
    }
    if (bgr.step[0] < static_cast<std::size_t>(bgr.cols) * 3u) {
        return false;
    }

    // SnowAir 对齐：检测器通常只缩小、不放大。竖长/方形小图的细窄竖列容易漏检，
    // 在像素预算内先把长边补到 960；横向小图保持原尺寸，避免无谓变慢。
    cv::Mat scaled;
    cv::Mat input = bgr;
    float coordinateScale = 1.0f;
    const int originalWidth = bgr.cols;
    const int originalHeight = bgr.rows;
    const int longSide = std::max(originalWidth, originalHeight);
    if (longSide < 960 && originalHeight >= originalWidth) {
        const float scale = std::min(960.0f / static_cast<float>(longSide), 3.0f);
        const int scaledWidth = std::max(1, static_cast<int>(std::lround(originalWidth * scale)));
        const int scaledHeight = std::max(1, static_cast<int>(std::lround(originalHeight * scale)));
        if (static_cast<int64_t>(scaledWidth) * scaledHeight <= 4'000'000) {
            cv::resize(bgr, scaled, cv::Size(scaledWidth, scaledHeight), 0.0, 0.0, cv::INTER_LINEAR);
            if (!scaled.empty()) {
                input = scaled;
                coordinateScale = 1.0f / scale;
            }
        }
    }
    const std::size_t inputBytes = static_cast<std::size_t>(input.step[0]) * input.rows;

    lw_ocr_info info;
    m_impl->infoInit(&info);
    m_impl->getInfo(m_impl->ocr, &info);
    std::uint32_t lineCapacity = std::max<std::uint32_t>(info.max_line_capacity, 64u);
    std::uint64_t textCapacity = std::max<std::uint64_t>(info.max_text_capacity, 4096u);

    std::vector<lw_ocr_line> lines(lineCapacity);
    std::vector<char> text(static_cast<std::size_t>(textCapacity) + 1u, '\0');

    lw_ocr_result result;
    m_impl->resultInit(&result);
    lw_error error;
    m_impl->errorInit(&error);

    const auto start = std::chrono::steady_clock::now();
    lw_status status = m_impl->run(
        m_impl->ocr, input.data, static_cast<std::uint64_t>(inputBytes),
        static_cast<std::uint32_t>(input.cols), static_cast<std::uint32_t>(input.rows),
        static_cast<std::uint32_t>(input.step[0]), lines.data(), lineCapacity, text.data(),
        textCapacity, &result, &error);
    long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    if (status == LW_STATUS_OUT_OF_BOUNDS &&
        (result.required_line_capacity > lineCapacity || result.required_text_capacity > textCapacity)) {
        lineCapacity = std::max(result.required_line_capacity, lineCapacity);
        textCapacity = std::max(result.required_text_capacity, textCapacity);
        lines.assign(lineCapacity, lw_ocr_line{});
        text.assign(static_cast<std::size_t>(textCapacity) + 1u, '\0');
        m_impl->resultInit(&result);
        m_impl->errorInit(&error);
        const auto retryStart = std::chrono::steady_clock::now();
        status = m_impl->run(
            m_impl->ocr, input.data, static_cast<std::uint64_t>(inputBytes),
            static_cast<std::uint32_t>(input.cols), static_cast<std::uint32_t>(input.rows),
            static_cast<std::uint32_t>(input.step[0]), lines.data(), lineCapacity, text.data(),
            textCapacity, &result, &error);
        elapsedMs += std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - retryStart).count();
    }

    if (status != LW_STATUS_OK) {
        LOG_WARN("LwPpocr: inference failed: {} {}",
                 m_impl->statusString ? m_impl->statusString(status) : "?", error.message);
        return false;
    }

    out.clear();
    out.reserve(result.line_count);
    const std::size_t textBytes = textCapacity;
    for (std::uint32_t i = 0; i < result.line_count && i < lineCapacity; ++i) {
        const lw_ocr_line& line = lines[i];
        if (line.text_offset > textBytes || line.text_length > textBytes - line.text_offset) {
            continue;
        }
        OcrResult item;
        item.text.assign(text.data() + line.text_offset, static_cast<std::size_t>(line.text_length));
        if (item.text.empty()) {
            continue;
        }
        item.confidence = line.recognition_score;
        if (item.confidence < 0.5f) {
            continue;
        }

        const float minX = std::min({line.box.x1, line.box.x2, line.box.x3, line.box.x4}) * coordinateScale;
        const float maxX = std::max({line.box.x1, line.box.x2, line.box.x3, line.box.x4}) * coordinateScale;
        const float minY = std::min({line.box.y1, line.box.y2, line.box.y3, line.box.y4}) * coordinateScale;
        const float maxY = std::max({line.box.y1, line.box.y2, line.box.y3, line.box.y4}) * coordinateScale;
        const int x0 = std::clamp(static_cast<int>(std::floor(minX)), 0, originalWidth);
        const int x1 = std::clamp(static_cast<int>(std::ceil(maxX)), 0, originalWidth);
        const int y0 = std::clamp(static_cast<int>(std::floor(minY)), 0, originalHeight);
        const int y1 = std::clamp(static_cast<int>(std::ceil(maxY)), 0, originalHeight);
        if (x1 <= x0 || y1 <= y0) {
            continue;
        }
        item.box = cv::Rect(x0, y0, x1 - x0, y1 - y0);
        item.charBoxes = splitCharBoxes(item.text, item.box);
        item.layoutRegionId = 0;
        item.alignedRowId = -1;
        out.push_back(std::move(item));
    }

    stats = DeepOcrRunStats{};
    stats.totalMs = elapsedMs;
    stats.loadMs = 0;
    stats.detMs = 0;
    stats.recMs = 0;
    stats.detectedQuads = result.detected_count;
    stats.stripCount = out.size();
    stats.activeSessions = 1;
    stats.detectedScript = "cjk";
    stats.engineGeneration = "lw-v6";
    stats.activeTier = activeTierName();
    stats.activeBackend = activeBackendName();
    stats.bucketProfile = "lw_ppocr_c";
    return true;
}

void LwPpocrEngine::shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_impl) {
        m_impl->unload();
    }
}

} // namespace tools3000::ocr
