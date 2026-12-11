#include "capture/CaptureToolbarCustomization.h"

#include "core/config/ConfigManager.h"

#include <algorithm>
#include <unordered_set>

namespace tools3000::capture {
namespace {

constexpr std::size_t kMaxToolbarItems = 64;

const std::vector<ToolbarItemDescriptor> kToolbarItemCatalog = {
    {"tool.shape", "capture.toolbarItemShape", "tools"},
    {"tool.pen", "capture.toolbarItemPen", "tools"},
    {"tool.arrow", "capture.toolbarItemArrow", "tools"},
    {"tool.text", "capture.toolbarItemText", "tools"},
    {"tool.number", "capture.toolbarItemNumber", "tools"},
    {"tool.magnifier", "capture.toolbarItemMagnifier", "tools"},
    {"tool.mosaic", "capture.toolbarItemMosaic", "tools"},
    {"tool.inpaint", "capture.toolbarItemInpaint", "tools"},
    {"action.undo", "capture.toolbarItemUndo", "ops"},
    {"action.redo", "capture.toolbarItemRedo", "ops"},
    {"action.ocr", "capture.actionShortcutOcr", "system"},
    {"action.translate", "capture.actionShortcutTranslate", "system"},
    {"action.qrcode", "capture.actionShortcutQrCode", "system"},
    {"action.pin", "capture.actionShortcutPin", "system"},
    {"action.scroll", "capture.actionShortcutScrollCapture", "system"},
    {"action.record", "capture.toolbarItemRecord", "system"},
    {"action.beauty", "capture.toolbarItemBeauty", "system"},
    {"action.copy", "capture.toolbarItemCopy", "actions"},
    {"action.quicksave", "capture.toolbarItemQuickSave", "actions"},
    {"action.cancel", "capture.toolbarItemCancel", "actions"},
    {"action.confirm", "capture.toolbarItemConfirm", "actions"},
};

const ToolbarItemDescriptor* findDescriptor(const std::string& id) {
    for (const auto& descriptor : kToolbarItemCatalog) {
        if (id == descriptor.id) {
            return &descriptor;
        }
    }
    return nullptr;
}

std::vector<std::string> normalizeIdList(const std::vector<std::string>& ids) {
    std::vector<std::string> normalized;
    normalized.reserve(std::min(ids.size(), kMaxToolbarItems));
    std::unordered_set<std::string> seen;
    for (const auto& id : ids) {
        if (normalized.size() >= kMaxToolbarItems) {
            break;
        }
        if (id.empty() || !findDescriptor(id) || !seen.insert(id).second) {
            continue;
        }
        normalized.push_back(id);
    }
    return normalized;
}

}  // namespace

const std::vector<ToolbarItemDescriptor>& toolbarItemCatalog() {
    return kToolbarItemCatalog;
}

bool isToolbarItemId(const std::string& id) {
    return findDescriptor(id) != nullptr;
}

std::string toolbarItemGroup(const std::string& id) {
    const auto* descriptor = findDescriptor(id);
    return descriptor ? std::string(descriptor->group) : std::string{};
}

ToolbarCustomization sanitizeToolbarCustomization(const std::vector<std::string>& hidden,
                                                  const std::vector<std::string>& order) {
    ToolbarCustomization customization;
    customization.hidden = normalizeIdList(hidden);
    customization.order = normalizeIdList(order);
    return customization;
}

ToolbarCustomization loadToolbarCustomization() {
    auto& config = tools3000::core::ConfigManager::instance();
    const auto hidden = config.get<std::vector<std::string>>("/capture/toolbarHidden", {});
    const auto order = config.get<std::vector<std::string>>("/capture/toolbarOrder", {});
    return sanitizeToolbarCustomization(hidden, order);
}

}  // namespace tools3000::capture
