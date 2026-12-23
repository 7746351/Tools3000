#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// LwPpocrEngine — 基于 lw.PPOCR.C 纯 C 运行时的轻量 OCR 后端
//
// 特点:
//   1. 运行时通过 LoadLibrary 加载 lw_ppocr_c.dll，不引入 ONNX Runtime / OpenCV DNN 推理依赖
//   2. 使用随包分发的 PP-OCRv6 Small LWM 模型，纯 CPU 推理，适合离线环境开箱即用
//   3. 仅输出行级四点框与整行 UTF-8 文本；字符级 charBoxes 按码点均分行框近似生成
//
// 版权声明: Copyright (c) 2026 Yy1 (yuan278501381) & Tools3000 contributors. GPL-3.0 License.
// ─────────────────────────────────────────────────────────────────────────────

#include "ocr/OcrEngine.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tools3000::ocr {

struct DeepOcrRunStats;

class LwPpocrEngine {
public:
    static LwPpocrEngine& instance();

    /// 模型与 DLL 是否齐备（不触发 DLL 加载与模型创建）
    bool isRunnable() const;

    /// 当前是否应使用 lw.PPOCR.C 后端。
    /// - TOOLS3000_OCR_BACKEND=lw 强制启用（不可用时回退旧引擎）
    /// - auto（默认）：仅当旧 DeepOCR 模型未安装且本后端可用时启用，保证旧用户默认行为不变
    bool shouldUse(bool deepEngineInstalled) const;

    /// 识别 BGR8 图像；成功后填充 lines 与 stats。失败返回 false，由调用方回退旧引擎。
    bool extractText(const cv::Mat& bgr, std::vector<OcrResult>& out, DeepOcrRunStats& stats);

    void shutdown();

    std::string activeBackendName() const { return "lw_ppocr_c_cpu"; }
    std::string activeTierName() const { return "ppocrv6-small-lw"; }

private:
    LwPpocrEngine();
    ~LwPpocrEngine();
    LwPpocrEngine(const LwPpocrEngine&) = delete;
    LwPpocrEngine& operator=(const LwPpocrEngine&) = delete;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
    mutable std::mutex m_mutex;
};

} // namespace tools3000::ocr
