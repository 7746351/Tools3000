// ─────────────────────────────────────────────────────────────────────────────
// SnowShotOcrEngine.cpp — SnowShot OCR protocol v8 的最小 Win32 进程客户端
// ─────────────────────────────────────────────────────────────────────────────

#include "ocr/SnowShotOcrEngine.h"

#include "ocr/DeepOcrEngine.h"
#include "core/logger/Logger.h"
#include "core/utils/WinUtils.h"

#include <opencv2/imgproc.hpp>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string_view>
#include <vector>

namespace tools3000::ocr {

namespace fs = std::filesystem;
namespace chrono = std::chrono;

namespace {

constexpr std::uint16_t kProtocolVersion = 8;
constexpr std::uint32_t kProtocolMagic = 0x52434f53u; // "SOCR" little endian
constexpr std::uint32_t kSlotMagic = 0x544f4c53u;     // "SLOT" little endian
constexpr std::size_t kFrameHeaderBytes = 20;
constexpr std::size_t kSlotHeaderBytes = 32;
constexpr std::size_t kMaxFrameBytes = 1024u * 1024u;
constexpr DWORD kReadyTimeoutMs = 20'000;
constexpr DWORD kSessionTimeoutMs = 180'000;
constexpr DWORD kRecognitionTimeoutMs = 180'000;
constexpr DWORD kParagraphTimeoutMs = 60'000;

enum FrameKind : std::uint16_t {
    Hello = 1,
    Ready = 2,
    Complete = 5,
    Shutdown = 6,
    ShutdownAck = 7,
    PrepareSession = 8,
    SessionReady = 9,
    AttachBuffer = 12,
    BufferAttached = 13,
    Recognize = 14,
    ImageConsumed = 15,
    DetachBuffer = 16,
    BufferDetached = 17,
    Submit = 3,
    GroupParagraphs = 21,
    ParagraphsComplete = 22,
};

std::wstring envValue(const wchar_t* name) {
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(name, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return {};
    buffer.resize(length);
    return buffer;
}

std::string lowerAscii(std::string value) {
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

std::string backendPreference() {
    return lowerAscii(tools3000::core::WinUtils::wstringToUtf8(envValue(L"TOOLS3000_OCR_BACKEND")));
}

bool isFile(const fs::path& path) {
    std::error_code ec;
    return !path.empty() && fs::is_regular_file(path, ec) && !ec;
}

fs::path firstExistingFile(const std::vector<fs::path>& candidates) {
    for (const auto& path : candidates) {
        if (isFile(path)) return path;
    }
    return {};
}

struct AssetLayout {
    fs::path runtime;
    fs::path detector;
    fs::path recognizer;
    fs::path paragraphModel;
    fs::path workDirectory;

    bool complete() const { return !runtime.empty() && !detector.empty() && !recognizer.empty(); }
};

AssetLayout resolveAssets() {
    AssetLayout assets;
    const fs::path exeDir = tools3000::core::WinUtils::getExeDirectory();
    const fs::path resources = exeDir / L"resources";
    const fs::path root = resources / L"snowshot-ocr";
    const fs::path models = resources / L"models" / L"ppocrv6-small-onnx";

    fs::path runtimeEnv = envValue(L"TOOLS3000_SNOWSHOT_OCR_EXE");
    if (isFile(runtimeEnv)) assets.runtime = runtimeEnv;
    if (assets.runtime.empty()) {
        assets.runtime = firstExistingFile({
            root / L"snow-ocr-process.exe",
            root / L"runtime" / L"snow-ocr-process.exe",
            exeDir / L"snow-ocr-process.exe",
        });
    }

    fs::path modelEnv = envValue(L"TOOLS3000_SNOWSHOT_OCR_MODEL_DIR");
    std::vector<fs::path> modelDirs;
    if (!modelEnv.empty()) modelDirs.emplace_back(modelEnv);
    modelDirs.push_back(models);
    modelDirs.push_back(exeDir / L"models" / L"ocr" / L"ppocrv6-small-onnx");
    modelDirs.push_back(exeDir / L"models" / L"ppocrv6-small-onnx");

    for (const auto& dir : modelDirs) {
        if (assets.detector.empty()) {
            assets.detector = firstExistingFile({dir / L"det.onnx", dir / L"ch_PP-OCRv6_det_small.onnx"});
        }
        if (assets.recognizer.empty()) {
            assets.recognizer = firstExistingFile({dir / L"rec.onnx", dir / L"ch_PP-OCRv6_rec_small.onnx"});
        }
        if (!assets.detector.empty() && !assets.recognizer.empty()) break;
    }

    const fs::path paragraphEnv = envValue(L"TOOLS3000_SNOWSHOT_PARAGRAPH_MODEL");
    if (isFile(paragraphEnv)) {
        assets.paragraphModel = paragraphEnv;
    } else {
        assets.paragraphModel = firstExistingFile({
            root / L"line2para.onnx",
            models / L"line2para.onnx",
            resources / L"models" / L"line2para.onnx",
        });
    }
    assets.workDirectory = assets.runtime.empty() ? exeDir : assets.runtime.parent_path();
    return assets;
}

void appendU8(std::vector<std::uint8_t>& out, std::uint8_t value) {
    out.push_back(value);
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xff));
}

void appendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xff));
}

void appendF32(std::vector<std::uint8_t>& out, float value) {
    static_assert(sizeof(float) == sizeof(std::uint32_t));
    std::uint32_t raw = 0;
    std::memcpy(&raw, &value, sizeof(raw));
    appendU32(out, raw);
}

void appendString(std::vector<std::uint8_t>& out, const std::string& value) {
    appendU32(out, static_cast<std::uint32_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
}

bool takeU8(const std::vector<std::uint8_t>& data, std::size_t& offset, std::uint8_t& value) {
    if (offset + 1 > data.size()) return false;
    value = data[offset++];
    return true;
}

bool takeU32(const std::vector<std::uint8_t>& data, std::size_t& offset, std::uint32_t& value) {
    if (offset + 4 > data.size()) return false;
    value = 0;
    for (int i = 0; i < 4; ++i) value |= static_cast<std::uint32_t>(data[offset + i]) << (i * 8);
    offset += 4;
    return true;
}

bool takeU64(const std::vector<std::uint8_t>& data, std::size_t& offset, std::uint64_t& value) {
    if (offset + 8 > data.size()) return false;
    value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<std::uint64_t>(data[offset + i]) << (i * 8);
    offset += 8;
    return true;
}

bool takeF32(const std::vector<std::uint8_t>& data, std::size_t& offset, float& value) {
    std::uint32_t raw = 0;
    if (!takeU32(data, offset, raw)) return false;
    std::memcpy(&value, &raw, sizeof(value));
    return std::isfinite(value);
}

bool takeString(const std::vector<std::uint8_t>& data, std::size_t& offset, std::string& value) {
    std::uint32_t length = 0;
    if (!takeU32(data, offset, length) || length > data.size() - offset) return false;
    value.assign(reinterpret_cast<const char*>(data.data() + offset), length);
    offset += length;
    return true;
}

std::size_t utf8CodepointCount(std::string_view text) {
    std::size_t count = 0;
    for (const unsigned char c : text) {
        if ((c & 0xc0u) != 0x80u) ++count;
    }
    return count;
}

std::vector<cv::Rect> splitCharBoxes(std::string_view text, const cv::Rect& box) {
    const std::size_t count = utf8CodepointCount(text);
    if (count == 0 || box.width <= 0 || box.height <= 0) return {};
    std::vector<cv::Rect> boxes;
    boxes.reserve(count);
    if (box.height > box.width) {
        for (std::size_t i = 0; i < count; ++i) {
            const int y0 = box.y + static_cast<int>(static_cast<std::int64_t>(box.height) * i / count);
            const int y1 = box.y + static_cast<int>(static_cast<std::int64_t>(box.height) * (i + 1) / count);
            boxes.emplace_back(box.x, y0, box.width, std::max(1, y1 - y0));
        }
    } else {
        for (std::size_t i = 0; i < count; ++i) {
            const int x0 = box.x + static_cast<int>(static_cast<std::int64_t>(box.width) * i / count);
            const int x1 = box.x + static_cast<int>(static_cast<std::int64_t>(box.width) * (i + 1) / count);
            boxes.emplace_back(x0, box.y, std::max(1, x1 - x0), box.height);
        }
    }
    return boxes;
}

std::string windowsErrorText(DWORD error) {
    return "Win32 error " + std::to_string(error);
}

} // namespace

struct SnowShotOcrEngine::Impl {
    AssetLayout assets;
    std::wstring runtimeDisplayPath;
    std::string lastError;
    std::uint64_t nextRequestId = 1;
    std::uint64_t generation = 1;

    HANDLE process = nullptr;
    HANDLE stdinWrite = INVALID_HANDLE_VALUE;
    HANDLE stdoutRead = INVALID_HANDLE_VALUE;

    HANDLE mapping = nullptr;
    void* mappingView = nullptr;
    fs::path mappingPath;
    std::uint64_t mappingGeneration = 0;
    std::uint64_t sequence = 0;
    // Submit 的 operation id 同时是运行时内部的 staged image id；
    // Recognize / GroupParagraphs 必须复用它，否则运行时判定归属不符并退出。
    std::uint64_t stagedToken = 0;
    std::uint32_t imageWidth = 0;
    std::uint32_t imageHeight = 0;
    bool sessionReady = false;
    bool ready = false;

    ~Impl() { stop(); }

    void setError(std::string error) {
        lastError = std::move(error);
        LOG_WARN("SnowShotOcr: {}", lastError);
    }

    void closeMapping() {
        if (mappingView != nullptr) UnmapViewOfFile(mappingView);
        mappingView = nullptr;
        if (mapping != nullptr && mapping != INVALID_HANDLE_VALUE) CloseHandle(mapping);
        mapping = nullptr;
        if (!mappingPath.empty()) DeleteFileW(mappingPath.c_str());
        mappingPath.clear();
        mappingGeneration = 0;
    }

    void stop(bool sendShutdown = false) {
        if (sendShutdown && process != nullptr && stdinWrite != INVALID_HANDLE_VALUE) {
            try {
                writeFrame(Shutdown, 0, {}, 2'000);
                DWORD wait = WaitForSingleObject(process, 3'000);
                if (wait == WAIT_TIMEOUT) TerminateProcess(process, 1);
            } catch (...) {
                TerminateProcess(process, 1);
            }
        } else if (process != nullptr) {
            TerminateProcess(process, 1);
        }
        if (process != nullptr) {
            WaitForSingleObject(process, 2'000);
            CloseHandle(process);
        }
        process = nullptr;
        if (stdinWrite != INVALID_HANDLE_VALUE) CloseHandle(stdinWrite);
        if (stdoutRead != INVALID_HANDLE_VALUE) CloseHandle(stdoutRead);
        stdinWrite = INVALID_HANDLE_VALUE;
        stdoutRead = INVALID_HANDLE_VALUE;
        closeMapping();
        ready = false;
        sessionReady = false;
        ++generation;
    }

    bool writeAll(const void* data, std::size_t bytes, DWORD timeoutMs) {
        if (stdinWrite == INVALID_HANDLE_VALUE || bytes == 0) return bytes == 0;
        // 匿名管道没有可靠的写超时；正常帧都很小，阻塞通常意味着子进程已死。
        DWORD written = 0;
        if (!WriteFile(stdinWrite, data, static_cast<DWORD>(bytes), &written, nullptr) ||
            written != static_cast<DWORD>(bytes)) {
            setError("failed to write runtime stdin: " + windowsErrorText(GetLastError()));
            return false;
        }
        (void)timeoutMs;
        return true;
    }

    bool readExact(void* data, std::size_t bytes, DWORD timeoutMs) {
        auto* destination = static_cast<std::uint8_t*>(data);
        std::size_t remaining = bytes;
        const auto deadline = chrono::steady_clock::now() + chrono::milliseconds(timeoutMs);
        while (remaining > 0) {
            if (process != nullptr && WaitForSingleObject(process, 0) == WAIT_OBJECT_0) {
                DWORD exitCode = 0;
                GetExitCodeProcess(process, &exitCode);
                setError("runtime exited before replying (code=" + std::to_string(exitCode) + ")");
                return false;
            }
            DWORD available = 0;
            if (!PeekNamedPipe(stdoutRead, nullptr, 0, nullptr, &available, nullptr)) {
                setError("failed to inspect runtime stdout: " + windowsErrorText(GetLastError()));
                return false;
            }
            if (available == 0) {
                if (chrono::steady_clock::now() >= deadline) {
                    setError("timed out waiting for runtime response");
                    return false;
                }
                Sleep(10);
                continue;
            }
            const DWORD want = static_cast<DWORD>(std::min<std::size_t>(remaining, 64u * 1024u));
            DWORD read = 0;
            if (!ReadFile(stdoutRead, destination, want, &read, nullptr) || read == 0) {
                setError("runtime stdout closed: " + windowsErrorText(GetLastError()));
                return false;
            }
            destination += read;
            remaining -= read;
        }
        return true;
    }

    bool writeFrame(std::uint16_t kind, std::uint64_t requestId,
                    const std::vector<std::uint8_t>& payload, DWORD timeoutMs = 10'000) {
        if (payload.size() > kMaxFrameBytes) {
            setError("outgoing protocol frame exceeds 1 MiB");
            return false;
        }
        std::uint8_t header[kFrameHeaderBytes]{};
        const std::uint32_t magic = kProtocolMagic;
        const std::uint16_t version = kProtocolVersion;
        const std::uint32_t size = static_cast<std::uint32_t>(payload.size());
        std::memcpy(header, &magic, 4);
        std::memcpy(header + 4, &version, 2);
        std::memcpy(header + 6, &kind, 2);
        std::memcpy(header + 8, &requestId, 8);
        std::memcpy(header + 16, &size, 4);
        return writeAll(header, sizeof(header), timeoutMs) && writeAll(payload.data(), payload.size(), timeoutMs);
    }

    struct Frame {
        std::uint16_t kind = 0;
        std::uint64_t requestId = 0;
        std::vector<std::uint8_t> payload;
    };

    bool readFrame(Frame& frame, DWORD timeoutMs) {
        std::uint8_t header[kFrameHeaderBytes];
        if (!readExact(header, sizeof(header), timeoutMs)) return false;
        std::uint32_t magic = 0, size = 0;
        std::uint16_t version = 0, kind = 0;
        std::uint64_t requestId = 0;
        std::memcpy(&magic, header, 4);
        std::memcpy(&version, header + 4, 2);
        std::memcpy(&kind, header + 6, 2);
        std::memcpy(&requestId, header + 8, 8);
        std::memcpy(&size, header + 16, 4);
        if (magic != kProtocolMagic || version != kProtocolVersion || size > kMaxFrameBytes) {
            setError("invalid runtime protocol frame");
            return false;
        }
        frame.kind = kind;
        frame.requestId = requestId;
        frame.payload.resize(size);
        return size == 0 || readExact(frame.payload.data(), size, timeoutMs);
    }

    bool start() {
        if (process != nullptr && ready) return true;
        stop();
        assets = resolveAssets();
        if (!assets.complete()) {
            setError("runtime or ONNX models are missing");
            return false;
        }
        runtimeDisplayPath = tools3000::core::WinUtils::pathToUtf8(assets.runtime);

        SECURITY_ATTRIBUTES security{};
        security.nLength = sizeof(security);
        security.bInheritHandle = TRUE;
        HANDLE childStdinRead = INVALID_HANDLE_VALUE;
        HANDLE childStdoutWrite = INVALID_HANDLE_VALUE;
        if (!CreatePipe(&childStdinRead, &stdinWrite, &security, 0) ||
            !CreatePipe(&stdoutRead, &childStdoutWrite, &security, 0)) {
            setError("CreatePipe failed: " + windowsErrorText(GetLastError()));
            if (childStdinRead != INVALID_HANDLE_VALUE) CloseHandle(childStdinRead);
            if (childStdoutWrite != INVALID_HANDLE_VALUE) CloseHandle(childStdoutWrite);
            stop();
            return false;
        }
        SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);

        // GUI 进程通常没有 stderr 句柄；给运行时一个可继承的 NUL 作为诊断输出，
        // 既避免子进程写诊断失败，也不会污染 stdout 协议流。
        HANDLE nullStderr = CreateFileW(L"NUL", GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                                        OPEN_EXISTING, 0, nullptr);

        std::wstring command = L"\"" + assets.runtime.wstring() + L"\"";
        std::vector<wchar_t> mutableCommand(command.begin(), command.end());
        mutableCommand.push_back(L'\0');
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = childStdinRead;
        startup.hStdOutput = childStdoutWrite;
        startup.hStdError = nullStderr != INVALID_HANDLE_VALUE
                                ? nullStderr
                                : GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION processInfo{};
        const BOOL created = CreateProcessW(
            assets.runtime.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, assets.workDirectory.c_str(), &startup, &processInfo);
        CloseHandle(childStdinRead);
        CloseHandle(childStdoutWrite);
        if (nullStderr != INVALID_HANDLE_VALUE) CloseHandle(nullStderr);
        if (!created) {
            setError("CreateProcessW failed for " + runtimeDisplayPath + ": " + windowsErrorText(GetLastError()));
            stop();
            return false;
        }
        process = processInfo.hProcess;
        CloseHandle(processInfo.hThread);

        if (!writeFrame(Hello, 0, {})) return false;
        Frame readyFrame;
        if (!readFrame(readyFrame, kReadyTimeoutMs) || readyFrame.kind != Ready || readyFrame.requestId != 0) {
            setError("runtime did not return Ready");
            return false;
        }
        std::size_t offset = 0;
        std::uint8_t success = 0;
        std::string provider, version;
        std::uint32_t protocol = 0;
        if (!takeU8(readyFrame.payload, offset, success) || success != 1 ||
            !takeString(readyFrame.payload, offset, provider) ||
            !takeString(readyFrame.payload, offset, version) ||
            !takeU32(readyFrame.payload, offset, protocol) || protocol != kProtocolVersion) {
            setError("invalid Ready payload");
            return false;
        }
        ready = true;
        LOG_INFO("SnowShotOcr: runtime ready (version={}, provider={})", version, provider);
        return prepareSession();
    }

    bool prepareSession() {
        if (sessionReady) return true;
        std::vector<std::uint8_t> payload;
        appendU8(payload, 0); // legacy resize, ignored
        appendU8(payload, 0); // accuracy-first detection
        appendU8(payload, 0); // CPU only
        appendString(payload, tools3000::core::WinUtils::pathToUtf8(assets.detector));
        appendString(payload, tools3000::core::WinUtils::pathToUtf8(assets.recognizer));
        appendString(payload, ""); // 1.5.8 uses metadata embedded in rec.onnx
        const std::uint64_t requestId = nextRequestId++;
        if (!writeFrame(PrepareSession, requestId, payload)) return false;
        Frame response;
        if (!readFrame(response, kSessionTimeoutMs) || response.kind != SessionReady ||
            response.requestId != requestId || response.payload.size() != 1 || response.payload[0] != 1) {
            setError("detection/recognition session preparation failed");
            return false;
        }
        sessionReady = true;
        return true;
    }

    bool attachBuffer(std::uint32_t width, std::uint32_t height, const cv::Mat& bgr) {
        const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height * 4;
        if (width == 0 || height == 0 || pixels > 3840ull * 2160ull * 4ull) {
            setError("image exceeds SnowShot 3840x2160 RGBA limit");
            return false;
        }
        const std::uint64_t bytes = kSlotHeaderBytes + pixels;
        closeMapping();

        // The runtime opens the path with File::open and memmaps it. A regular
        // temporary file therefore works without any named kernel object.
        std::error_code ec;
        const fs::path tempDir = fs::temp_directory_path(ec);
        if (ec) {
            setError("cannot resolve temporary directory");
            return false;
        }
        const fs::path newMappingPath = tempDir /
            ("tools3000-snowshot-" + std::to_string(GetCurrentProcessId()) + "-" +
             std::to_string(GetTickCount64()) + "-" + std::to_string(nextRequestId++) + ".bin");
        HANDLE file = CreateFileW(newMappingPath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            setError("failed to create image mapping file: " + windowsErrorText(GetLastError()));
            return false;
        }
        LARGE_INTEGER size{};
        size.QuadPart = static_cast<LONGLONG>(bytes);
        if (!SetFilePointerEx(file, size, nullptr, FILE_BEGIN) || !SetEndOfFile(file)) {
            setError("failed to size image mapping file: " + windowsErrorText(GetLastError()));
            CloseHandle(file);
            DeleteFileW(newMappingPath.c_str());
            return false;
        }
        mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, size.HighPart, size.LowPart, nullptr);
        const DWORD mappingError = GetLastError();
        CloseHandle(file);
        if (mapping == nullptr) {
            setError("CreateFileMappingW failed: " + windowsErrorText(mappingError));
            DeleteFileW(newMappingPath.c_str());
            return false;
        }
        mappingView = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, static_cast<SIZE_T>(bytes));
        if (mappingView == nullptr) {
            setError("MapViewOfFile failed: " + windowsErrorText(GetLastError()));
            closeMapping();
            return false;
        }
        mappingPath = newMappingPath; // retained until BufferDetached / process termination

        mappingGeneration = generation++;
        auto* header = static_cast<std::uint8_t*>(mappingView);
        std::memset(header, 0, kSlotHeaderBytes);
        const std::uint32_t stride = width * 4;
        const std::uint32_t byteCount = static_cast<std::uint32_t>(pixels);
        std::memcpy(header + 12, &width, 4);
        std::memcpy(header + 16, &height, 4);
        std::memcpy(header + 20, &stride, 4);
        std::memcpy(header + 24, &byteCount, 4);
        const std::uint32_t magic = kSlotMagic;
        std::memcpy(header + 28, &magic, 4);

        std::vector<std::uint8_t> payload;
        appendString(payload, tools3000::core::WinUtils::pathToUtf8(mappingPath));
        appendU64(payload, mappingGeneration);
        appendU64(payload, bytes);
        const std::uint64_t requestId = mappingGeneration;
        if (!writeFrame(AttachBuffer, requestId, payload)) return false;
        Frame response;
        if (!readFrame(response, 20'000) || response.kind != BufferAttached || response.requestId != requestId) {
            setError("runtime could not attach image mapping");
            return false;
        }

        imageWidth = width;
        imageHeight = height;
        return submitImage(&bgr);
    }

    bool submitImage(const cv::Mat* bgr) {
        if (mappingView == nullptr || imageWidth == 0 || imageHeight == 0) return false;
        auto* header = static_cast<std::uint8_t*>(mappingView);
        const std::uint32_t stride = imageWidth * 4;
        if (bgr != nullptr) {
            if (bgr->cols != static_cast<int>(imageWidth) || bgr->rows != static_cast<int>(imageHeight) ||
                bgr->channels() != 3) {
                setError("shared image dimensions changed");
                return false;
            }
            auto* destination = header + kSlotHeaderBytes;
            for (int y = 0; y < bgr->rows; ++y) {
                const auto* source = bgr->ptr<cv::Vec3b>(y);
                auto* row = destination + static_cast<std::size_t>(y) * stride;
                for (int x = 0; x < bgr->cols; ++x) {
                    // 协议槽位是 RGBA8888；OpenCV 是 BGR，需交换 R/B。
                    row[x * 4 + 0] = source[x][2];
                    row[x * 4 + 1] = source[x][1];
                    row[x * 4 + 2] = source[x][0];
                    row[x * 4 + 3] = 255;
                }
            }
        }

        sequence = nextRequestId++;
        const std::uint64_t sequenceValue = sequence;
        std::memcpy(header, &sequenceValue, 8);
        const std::uint32_t state = 1;
        std::memcpy(header + 8, &state, 4);
        std::atomic_thread_fence(std::memory_order_release);

        std::vector<std::uint8_t> submit;
        appendU64(submit, mappingGeneration);
        appendU32(submit, imageWidth);
        appendU32(submit, imageHeight);
        appendU32(submit, stride);
        appendU64(submit, sequence);
        if (!writeFrame(Submit, sequence, submit)) return false;
        Frame consumed;
        if (!readFrame(consumed, 30'000) || consumed.kind != ImageConsumed ||
            consumed.requestId != sequence || consumed.payload.size() != 16) {
            setError("runtime did not consume shared image");
            return false;
        }
        stagedToken = sequence;
        return true;
    }

    void detachBuffer() {
        if (mapping == nullptr) return;
        const std::uint64_t requestId = mappingGeneration;
        if (writeFrame(DetachBuffer, requestId, {})) {
            Frame response;
            if (readFrame(response, 10'000) && response.kind == BufferDetached && response.requestId == requestId) {
                closeMapping();
                return;
            }
        }
        // A failed detach leaves the process protocol uncertain; force restart
        // on the next call rather than reusing a stale mapping.
        stop();
    }

    struct RecognizedLine {
        std::string text;
        float confidence = 0.0f;
        float quad[8]{};
    };

    bool recognize(std::vector<RecognizedLine>& lines) {
        if (stagedToken == 0) {
            setError("recognition requested without a staged image");
            return false;
        }
        const std::uint64_t requestId = stagedToken;
        stagedToken = 0; // Recognize consumes the staged image regardless of outcome.
        if (!writeFrame(Recognize, requestId, {})) return false;
        Frame response;
        if (!readFrame(response, kRecognitionTimeoutMs) || response.kind != Complete ||
            response.requestId != requestId) {
            setError("recognition did not complete");
            return false;
        }
        std::size_t offset = 0;
        std::uint8_t status = 0;
        std::string message;
        if (!takeU8(response.payload, offset, status) || !takeString(response.payload, offset, message)) {
            setError("invalid recognition completion");
            return false;
        }
        if (status != 1) {
            setError(status == 2 ? "recognition cancelled" : "recognition failed: " + message);
            return false;
        }
        std::uint32_t count = 0;
        if (!takeU32(response.payload, offset, count)) {
            setError("recognition result has no line count");
            return false;
        }
        lines.clear();
        lines.reserve(std::min<std::uint32_t>(count, 10000));
        for (std::uint32_t i = 0; i < count; ++i) {
            RecognizedLine line;
            if (!takeString(response.payload, offset, line.text) ||
                !takeF32(response.payload, offset, line.confidence)) {
                setError("truncated recognition line");
                return false;
            }
            for (float& value : line.quad) {
                if (!takeF32(response.payload, offset, value)) {
                    setError("invalid recognition quad");
                    return false;
                }
            }
            lines.push_back(std::move(line));
        }
        if (offset != response.payload.size()) {
            setError("trailing bytes in recognition result");
            return false;
        }
        return true;
    }

    enum class GroupOutcome { Ok, Skipped, Failed };

    GroupOutcome groupParagraphs(const cv::Mat& bgr,
                                 const std::vector<RecognizedLine>& lines,
                                 std::vector<std::vector<std::uint32_t>>& groups) {
        groups.clear();
        if (assets.paragraphModel.empty() || lines.empty() || lines.size() > 10000) {
            return GroupOutcome::Skipped;
        }
        // Build the request before staging the image: if it cannot fit the frame
        // budget we must not leave a staged image behind for the next call.
        std::vector<std::uint8_t> payload;
        appendString(payload, tools3000::core::WinUtils::pathToUtf8(assets.paragraphModel));
        appendU8(payload, 0);
        appendU32(payload, static_cast<std::uint32_t>(lines.size()));
        for (const auto& line : lines) {
            for (float value : line.quad) appendF32(payload, value);
        }
        if (payload.size() > kMaxFrameBytes) return GroupOutcome::Skipped;

        // Recognize consumed the staged image. Paragraph grouping is a separate
        // work item and requires a fresh Submit/ImageConsumed of the same image.
        if (!submitImage(&bgr)) return GroupOutcome::Failed;
        const std::uint64_t requestId = stagedToken;
        stagedToken = 0; // GroupParagraphs consumes the staged image.
        if (!writeFrame(GroupParagraphs, requestId, payload)) return GroupOutcome::Failed;
        Frame response;
        if (!readFrame(response, kParagraphTimeoutMs) || response.kind != ParagraphsComplete ||
            response.requestId != requestId) {
            setError("paragraph grouping did not complete");
            return GroupOutcome::Failed;
        }
        std::size_t offset = 0;
        std::uint8_t status = 0;
        if (!takeU8(response.payload, offset, status)) return GroupOutcome::Failed;
        if (status != 1) {
            std::string message;
            takeString(response.payload, offset, message);
            setError("paragraph grouping unavailable: " + message);
            return GroupOutcome::Failed;
        }
        std::uint32_t groupCount = 0;
        if (!takeU32(response.payload, offset, groupCount)) return GroupOutcome::Failed;
        for (std::uint32_t g = 0; g < groupCount; ++g) {
            std::uint32_t memberCount = 0;
            if (!takeU32(response.payload, offset, memberCount) || memberCount > lines.size()) {
                return GroupOutcome::Failed;
            }
            std::vector<std::uint32_t> members;
            members.reserve(memberCount);
            for (std::uint32_t i = 0; i < memberCount; ++i) {
                std::uint32_t index = 0;
                if (!takeU32(response.payload, offset, index) || index >= lines.size()) {
                    return GroupOutcome::Failed;
                }
                members.push_back(index);
            }
            groups.push_back(std::move(members));
        }
        if (offset != response.payload.size()) return GroupOutcome::Failed;
        return GroupOutcome::Ok;
    }
};

SnowShotOcrEngine& SnowShotOcrEngine::instance() {
    static SnowShotOcrEngine engine;
    return engine;
}

SnowShotOcrEngine::SnowShotOcrEngine() : m_impl(std::make_unique<Impl>()) {}

SnowShotOcrEngine::~SnowShotOcrEngine() = default;

bool SnowShotOcrEngine::isRunnable() const {
    return resolveAssets().complete();
}

bool SnowShotOcrEngine::isExplicitlyRequested() const {
    const std::string preference = backendPreference();
    return preference == "snowshot" || preference == "snow-shot" || preference == "snow_shot";
}

bool SnowShotOcrEngine::shouldUse(bool deepEngineInstalled) const {
    if (isExplicitlyRequested()) return isRunnable();
    if (!backendPreference().empty()) return false;
    return !deepEngineInstalled && isRunnable();
}

std::string SnowShotOcrEngine::lastError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_impl->lastError;
}

bool SnowShotOcrEngine::extractText(const cv::Mat& bgr,
                                    std::vector<OcrResult>& out,
                                    DeepOcrRunStats& stats) {
    std::lock_guard<std::mutex> lock(m_mutex);
    out.clear();
    m_impl->lastError.clear();
    const auto started = chrono::steady_clock::now();
    if (bgr.empty() || bgr.type() != CV_8UC3) {
        m_impl->setError("input must be packed BGR8");
        return false;
    }
    if (static_cast<std::uint64_t>(bgr.cols) * bgr.rows > 3840ull * 2160ull) {
        m_impl->setError("image exceeds 3840x2160");
        return false;
    }

    bool ok = false;
    try {
        do {
            if (!m_impl->start()) break;
            if (!m_impl->attachBuffer(static_cast<std::uint32_t>(bgr.cols),
                                      static_cast<std::uint32_t>(bgr.rows), bgr)) break;
            std::vector<Impl::RecognizedLine> lines;
            if (!m_impl->recognize(lines)) break;

            std::vector<std::vector<std::uint32_t>> groups;
            const auto grouping = m_impl->groupParagraphs(bgr, lines, groups);
            if (grouping == Impl::GroupOutcome::Failed) {
                // Recognition results are already complete; keep them, but drop the
                // process because the protocol state is no longer trustworthy.
                LOG_WARN("SnowShotOcr: paragraph grouping failed; keeping ungrouped lines");
                groups.clear();
                m_impl->stop();
            }

            std::vector<int> paragraphByLine(lines.size(), -1);
            for (std::size_t g = 0; g < groups.size(); ++g) {
                for (std::uint32_t index : groups[g]) paragraphByLine[index] = static_cast<int>(g);
            }

            out.reserve(lines.size());
            for (std::size_t i = 0; i < lines.size(); ++i) {
                const auto& line = lines[i];
                if (line.text.empty() || line.confidence < 0.5f) continue;
                float minX = line.quad[0], maxX = line.quad[0];
                float minY = line.quad[1], maxY = line.quad[1];
                for (int p = 1; p < 4; ++p) {
                    minX = std::min(minX, line.quad[p * 2]);
                    maxX = std::max(maxX, line.quad[p * 2]);
                    minY = std::min(minY, line.quad[p * 2 + 1]);
                    maxY = std::max(maxY, line.quad[p * 2 + 1]);
                }
                const int x0 = std::clamp(static_cast<int>(std::floor(minX)), 0, bgr.cols);
                const int y0 = std::clamp(static_cast<int>(std::floor(minY)), 0, bgr.rows);
                const int x1 = std::clamp(static_cast<int>(std::ceil(maxX)), 0, bgr.cols);
                const int y1 = std::clamp(static_cast<int>(std::ceil(maxY)), 0, bgr.rows);
                if (x1 <= x0 || y1 <= y0) continue;

                OcrResult item;
                item.text = line.text;
                item.confidence = line.confidence;
                item.box = cv::Rect(x0, y0, x1 - x0, y1 - y0);
                item.charBoxes = splitCharBoxes(item.text, item.box);
                item.paragraphId = paragraphByLine[i];
                out.push_back(std::move(item));
            }
            ok = true;
        } while (false);
    } catch (const std::exception& e) {
        m_impl->setError(std::string("exception: ") + e.what());
        ok = false;
    } catch (...) {
        m_impl->setError("unknown exception");
        ok = false;
    }

    m_impl->detachBuffer();
    if (!ok) m_impl->stop();

    const auto elapsed = chrono::duration_cast<chrono::milliseconds>(
        chrono::steady_clock::now() - started).count();
    stats = DeepOcrRunStats{};
    stats.totalMs = elapsed;
    stats.detectedQuads = out.size();
    stats.engineGeneration = "snowshot-v6";
    stats.activeTier = activeTierName();
    stats.activeBackend = activeBackendName();
    if (ok) {
        LOG_INFO("SnowShotOcr: recognized {} lines in {} ms", out.size(), elapsed);
    }
    return ok;
}

void SnowShotOcrEngine::shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_impl->stop(true);
}

} // namespace tools3000::ocr
