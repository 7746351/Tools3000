#include "notes/ReminderService.h"

#include "core/i18n/UiI18n.h"
#include "core/utils/ThemeUtils.h"
#include "core/utils/WinUtils.h"
#include "notes/NotesStore.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <utility>

namespace tools3000::notes {
namespace {

constexpr auto kCheckInterval = std::chrono::seconds(30);
constexpr auto kStartupDelay = std::chrono::seconds(5);

std::wstring displayTitle(const TodoItem& todo) {
    if (!todo.title.empty()) {
        return tools3000::core::WinUtils::utf8ToWstring(todo.title);
    }
    return tools3000::core::trWCstr(L"未命名待办", L"Untitled task");
}

}  // namespace

ReminderService& ReminderService::instance() {
    static ReminderService service;
    return service;
}

void ReminderService::start(Notifier notifier) {
    std::lock_guard lock(m_mutex);
    if (notifier) {
        m_notifier = std::move(notifier);
    }
    if (m_running) {
        return;
    }
    m_stopRequested = false;
    m_running = true;
    m_thread = std::thread([this]() { run(); });
}

void ReminderService::stop() {
    {
        std::lock_guard lock(m_mutex);
        if (!m_running) {
            return;
        }
        m_stopRequested = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
    std::lock_guard lock(m_mutex);
    m_running = false;
}

void ReminderService::checkNow() {
    checkOnce();
}

void ReminderService::run() {
    {
        std::unique_lock lock(m_mutex);
        if (m_cv.wait_for(lock, kStartupDelay, [this]() { return m_stopRequested; })) {
            return;
        }
    }
    while (true) {
        checkOnce();
        std::unique_lock lock(m_mutex);
        if (m_cv.wait_for(lock, kCheckInterval, [this]() { return m_stopRequested; })) {
            return;
        }
    }
}

void ReminderService::checkOnce() {
    Notifier notifier;
    {
        std::lock_guard lock(m_mutex);
        notifier = m_notifier;
    }
    if (!notifier) {
        return;
    }
    auto& store = NotesStore::instance();
    if (!store.settings().remindersEnabled) {
        return;
    }

    const bool zh = tools3000::core::isUiLanguageChinese();
    const auto now = NotesStore::nowSeconds();
    for (const auto& todo : store.todos()) {
        if (todo.done || todo.dueAt <= 0) {
            continue;
        }
        if (todo.remindedForDueAt == todo.dueAt) {
            continue;
        }
        const std::int64_t remindAt =
            todo.dueAt - static_cast<std::int64_t>(std::max(0, todo.remindBeforeMinutes)) * 60;
        if (now < remindAt) {
            continue;
        }
        const std::wstring title = displayTitle(todo);
        std::wstring message;
        if (now >= todo.dueAt) {
            message = zh ? std::format(L"「{}」已到期", title)
                         : std::format(L"\"{}\" is due now", title);
        } else {
            const std::int64_t remainingMinutes =
                std::max<std::int64_t>(1, (todo.dueAt - now + 59) / 60);
            message = zh ? std::format(L"「{}」将在 {} 分钟后到期", title, remainingMinutes)
                         : std::format(L"\"{}\" is due in {} min", title, remainingMinutes);
        }
        notifier(tools3000::core::trWCstr(L"待办提醒", L"Task Reminder"), message);
        store.markReminderSent(todo.id, todo.dueAt);
    }
}

}  // namespace tools3000::notes
