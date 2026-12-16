#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// CaptureToolbarCustomization — 截图主工具栏「显隐 + 排序」自定义配置
//
// 设计约束:
//   1. 每个可自定义按钮拥有稳定 itemId，配置只持久化 id，不持久化下标；
//   2. 目录顺序即默认展示顺序，未写入配置时行为与默认工具栏完全一致；
//   3. 未知 id 一律剔除，避免旧版本配置或手改 JSON 污染布局。
// ─────────────────────────────────────────────────────────────────────────────

#ifndef TOOLS3000_CAPTURE_CAPTURE_TOOLBAR_CUSTOMIZATION_H
#define TOOLS3000_CAPTURE_CAPTURE_TOOLBAR_CUSTOMIZATION_H

#include <string>
#include <vector>

namespace tools3000::capture {

/// 可自定义工具栏按钮描述（id 为持久化单一事实源）
struct ToolbarItemDescriptor {
    const char* id = "";
    const char* labelKey = "";   // 前端 i18n key
    const char* group = "";      // tools / ops / system / actions，用于分隔线重算
};

/// 全部可自定义按钮，顺序即默认展示顺序
const std::vector<ToolbarItemDescriptor>& toolbarItemCatalog();

/// 用户自定义结果
struct ToolbarCustomization {
    std::vector<std::string> hidden;  // 被隐藏的 itemId
    std::vector<std::string> order;   // 期望展示顺序（可只包含部分 id）
};

/// 读取并归一化用户配置（未知 id / 重复项自动剔除）
ToolbarCustomization loadToolbarCustomization();

/// 纯函数归一化：供配置校验与单元测试复用
ToolbarCustomization sanitizeToolbarCustomization(const std::vector<std::string>& hidden,
                                                  const std::vector<std::string>& order);

/// 判断 id 是否为合法可自定义按钮
bool isToolbarItemId(const std::string& id);

/// 查询按钮所属分组（未知 id 返回空串）
std::string toolbarItemGroup(const std::string& id);

}  // namespace tools3000::capture

#endif  // TOOLS3000_CAPTURE_CAPTURE_TOOLBAR_CUSTOMIZATION_H
