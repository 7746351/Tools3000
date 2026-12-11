#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// ReminderService — 待办到期/临近到期提醒调度
//
// 独立后台线程每 30 秒巡检一次 NotesStore，命中提醒窗口时通过注入的 Notifier
// 弹出托盘气泡；提醒去重由 NotesStore 持久化保证，重启不重复轰炸。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_NOTES_REMINDERSERVICE_H
#define TOOLS3000_NOTES_REMINDERSERVICE_H

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace tools3000::notes {

class ReminderService {
public:
    using Notifier = std::function<void(const std::wstring& title, const std::wstring& message)>;

    static ReminderService& instance();

    /// 启动巡检线程（重复调用幂等）；notifier 为空时保留旧回调
    void start(Notifier notifier);
    void stop();

    /// 立即巡检一次（主线程安全，通知通过 notifier 回调触发）
    void checkNow();

private:
    ReminderService() = default;
    ~ReminderService() = default;
    ReminderService(const ReminderService&) = delete;
    ReminderService& operator=(const ReminderService&) = delete;

    void run();
    void checkOnce();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_thread;
    Notifier m_notifier;
    bool m_stopRequested = false;
    bool m_running = false;
};

}  // namespace tools3000::notes

#endif  // TOOLS3000_NOTES_REMINDERSERVICE_H
