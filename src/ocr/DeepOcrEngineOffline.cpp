#include "ocr/DeepOcrEngine.h"

#ifdef TOOLS3000_OFFLINE_BUILD

namespace tools3000::ocr {

bool DeepOcrEngine::startModelDownload(const std::string& tier) {
    (void)tier;
    std::lock_guard<std::mutex> lock(m_downloadMutex);
    m_lastDownloadError = "离线构建已禁用 OCR 模型远程下载，请通过「本地导入」选择已下载的模型文件。";
    return false;
}

bool DeepOcrEngine::startScriptPackDownload(const std::string& packId) {
    (void)packId;
    std::lock_guard<std::mutex> lock(m_downloadMutex);
    m_lastDownloadError = "离线构建已禁用语言包模型远程下载，请通过「本地导入」选择已下载的模型文件。";
    return false;
}

} // namespace tools3000::ocr

#endif
