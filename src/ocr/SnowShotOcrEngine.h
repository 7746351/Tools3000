#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// SnowShotOcrEngine — SnowShot OCR process protocol v8 的离线进程后端
//
// 只实现 Tools3000 需要的子集：Hello/Ready、Session、共享文件映射、Recognize
// 以及 line2para 段落分组。不链接 SnowShot / Rust 代码。
//
// 版权声明: Copyright (c) 2026 Yy1 (yuan278501381) & Tools3000 contributors.
// SnowShot OCR runtime: Copyright mg-chao and contributors, GPL-3.0-or-later.
// ─────────────────────────────────────────────────────────────────────────────

#include "ocr/OcrEngine.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tools3000::ocr {

struct DeepOcrRunStats;

class SnowShotOcrEngine {
public:
    static SnowShotOcrEngine& instance();

    /// runtime、检测/识别 ONNX 是否齐备（不启动进程）。
    bool isRunnable() const;

    /// 是否希望优先尝试 SnowShot。
    /// - TOOLS3000_OCR_BACKEND=snowshot：显式启用，优先级最高
    /// - auto：仅在旧 DeepOCR 模型未安装且本后端齐备时启用，避免改变老用户默认链路
    /// - lw/deep 等其他显式值：不自动启用
    bool shouldUse(bool deepEngineInstalled) const;

    /// 用户是否显式设置了 TOOLS3000_OCR_BACKEND=snowshot。
    bool isExplicitlyRequested() const;

    /// 识别 BGR8 图像，并在段落模型可用时填充 paragraphId。
    bool extractText(const cv::Mat& bgr, std::vector<OcrResult>& out, DeepOcrRunStats& stats);

    void shutdown();

    std::string activeBackendName() const { return "snowshot_ocr_process_cpu"; }
    std::string activeTierName() const { return "ppocrv6-small-onnx"; }
    std::string lastError() const;

private:
    SnowShotOcrEngine();
    ~SnowShotOcrEngine();
    SnowShotOcrEngine(const SnowShotOcrEngine&) = delete;
    SnowShotOcrEngine& operator=(const SnowShotOcrEngine&) = delete;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
    mutable std::mutex m_mutex;
};

} // namespace tools3000::ocr
