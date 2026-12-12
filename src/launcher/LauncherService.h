#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// LauncherService.h — 启动器检索与执行 IPC
//
// 复用既有离线索引：InstalledAppIndex（应用/拼音首字母/frecency）与
// SystemCommandCatalog（白名单系统命令），不引入任何网络或新索引。
// ─────────────────────────────────────────────────────────────────────────────

namespace tools3000::launcher {

void registerLauncherIpc();

}  // namespace tools3000::launcher
