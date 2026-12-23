#include "ocr/OcrEngine.h"
#include "ocr/DeepOcrEngine.h"
#include "ocr/SnowShotOcrEngine.h"
#include "ocr/LwPpocrEngine.h"
#include "core/i18n/UiI18n.h"
#include "core/logger/Logger.h"

#include <chrono>
#include <exception>
#include <string>

namespace tools3000::ocr {
namespace {

template <typename Engine>
bool runLocalBackend(Engine& eng, const cv::Mat& image, const char* name, const char* sourceId,
                     const std::string& activeEngine, std::string_view enginePref,
                     std::chrono::steady_clock::time_point tStart, OcrPageExtraction& outPage) {
    std::vector<OcrResult> results;
    DeepOcrRunStats stats{};
    bool ok = false;
    try {
        ok = eng.extractText(image, results, stats);
    } catch (const std::exception& e) {
        LOG_ERROR("OcrEngine: {} exception ({}), falling back", name, e.what());
    } catch (...) {
        LOG_ERROR("OcrEngine: {} unknown exception, falling back", name);
    }
    if (!ok || results.empty()) {
        LOG_WARN("OcrEngine: {} returned {} lines (enginePref={}), falling back", name, results.size(), enginePref);
        return false;
    }
    const std::string backend = eng.activeBackendName();
    const long long wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - tStart).count();
    LOG_INFO("OcrEngine: {} engine ok (backend={}, img={}x{})", name, backend, image.cols, image.rows);
    outPage.lines = std::move(results);
    outPage.activeEngine = activeEngine;
    outPage.engineSources = {OcrEngineSource{sourceId, backend, 0u, false}};
    outPage.elapsedMs = stats.totalMs > 0 ? stats.totalMs : wallMs;
    return true;
}

} // namespace

bool localOcrBackendAvailable() {
    return SnowShotOcrEngine::instance().isRunnable() || LwPpocrEngine::instance().isRunnable();
}

std::wstring localOcrBackendShortName(std::string_view id, bool isChineseUi) {
    if (id == "snowshot_ocr") {
        return tools3000::core::trWCstrFor(isChineseUi, L"SnowShot · PP-OCRv6", L"SnowShot · PP-OCRv6");
    }
    if (id == "lw_ppocr_c") {
        return tools3000::core::trWCstrFor(isChineseUi, L"轻量 PP-OCRv6", L"Lw PPOCRv6");
    }
    return {};
}

void shutdownLocalOcrBackends() {
    SnowShotOcrEngine::instance().shutdown();
    LwPpocrEngine::instance().shutdown();
}

bool OcrEngine::tryLocalOcrBackend(const cv::Mat& image, std::string_view enginePref,
                                   std::chrono::steady_clock::time_point tStart, OcrPageExtraction& outPage) {
    const bool autoMode = (enginePref == "auto");
    const bool wantSnow = (enginePref == "snowshot" || enginePref == "pane");
    const bool wantLw = (enginePref == "lw_ppocr" || enginePref == "lw" || enginePref == "lightweight");
    const bool snowRunnable = SnowShotOcrEngine::instance().isRunnable();
    const bool lwRunnable = LwPpocrEngine::instance().isRunnable();
    if (wantSnow || (autoMode && snowRunnable)) {
        if (!snowRunnable) {
            LOG_INFO("OcrEngine: SnowShot requested but runtime missing (enginePref={})", enginePref);
        } else if (runLocalBackend(SnowShotOcrEngine::instance(), image, "SnowShot", "snowshot_ocr",
                                   "snowshot", enginePref, tStart, outPage)) {
            return true;
        }
    }
    if (wantLw || (autoMode && !snowRunnable && lwRunnable)) {
        if (!lwRunnable) {
            LOG_INFO("OcrEngine: LwPpocr requested but DLL/model missing (enginePref={})", enginePref);
        } else if (runLocalBackend(LwPpocrEngine::instance(), image, "LwPpocr", "lw_ppocr_c",
                                   "lw_ppocr", enginePref, tStart, outPage)) {
            return true;
        }
    }
    return false;
}

} // namespace tools3000::ocr
