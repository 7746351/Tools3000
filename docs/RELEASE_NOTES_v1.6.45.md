# Tools3000 v1.6.45 Release Notes | 官方正式版发布说明

**[English](#english-release-highlights)** · **[简体中文说明](#本次重点更新与体验改进)** · **[Upgrade / 升级方式](#升级方式)**

---

## English Release Highlights

Welcome to **Tools3000 v1.6.45** (compared against **v1.6.44**). This release rebuilds the Notes & To-dos module as a native, SideNote-style desktop experience, and adds Markdown preview for every sticky note:

1. **Notes & To-dos Are Now a Native Multi-Window Desktop Experience**
   - A floating note tab sits on the right screen edge: left-click opens the panel, right-click creates a new note instantly.
   - Every note is its own always-on-top desktop window that stays out of the taskbar, keeps its own position and size, and works across monitors.
   - Drag a note to the left or right screen edge to dock it as a bookmark tab; tabs are sorted into slots and can be expanded back with one click.
   - Position, size, dock side, collapsed state and content are persisted automatically. Deleting a note still goes through the recycle bin, exactly as before.

2. **Four Popular Themes and Markdown Preview**
   - Graphite, Cloud, Rain and Amber themes are applied to the entry, the panel and every note at once.
   - Ruled-paper background is optional; note text stays plain-text editable while a one-click `M` toggle renders Markdown headings, lists, checklists, quotes, fenced code blocks and dividers.
   - The panel includes an at-a-glance to-do board (All / Today / Overdue / Important / Done) with due date, remind-before and important markers.

3. **Lower Memory, Same Data**
   - The module now renders through the native Rust/Slint pipeline instead of WebView2, cutting resident memory and startup latency while reusing the exact same notes/todos store.
   - All 16 UI languages reuse the existing single-source catalogs; if the native module is unavailable, Tools3000 falls back to the previous WebView2 implementation automatically.

**Upgrade**: In-app via `Settings -> Insights & About -> About -> Check for Updates` (supports both installer and portable builds), overwrite with `Tools3000-v1.6.45-Setup.exe` / `Tools3000-v1.6.45-win-x64-portable.zip`, or run `scoop update tools3000`.

---

## 本次重点更新与体验改进

欢迎升级至 **Tools3000 v1.6.45**（以已正式发布的 **v1.6.44** 为对比基线）。本次更新把「随记 / 待办」重做为侧笺式的原生桌面便签，并为每张便签加入 Markdown 预览：

### 1. 随记 / 待办改为原生多窗口桌面便签
- 屏幕右缘常驻一个便签入口：左键展开待办面板，右键立即新建一张便签。
- 每张便签都是独立的桌面浮窗，始终置顶、不占任务栏，位置和大小各自独立，支持多显示器。
- 把便签拖到屏幕左/右边缘会自动吸附成书签条，多张按槽位整齐排列；点 `›` 一键展开，点 `−` 重新收起。
- 位置、尺寸、停靠方向、收起状态与正文全部自动保存；删除仍沿用原有回收站软删除，不改变既有数据。

### 2. 四套热门主题与 Markdown 预览
- 提供石墨、云纸、雨蓝、暖黄四套主题，入口、面板、便签一处切换全局同步。
- 便签横线纸背景可随时开关；正文保持纯文本编辑，点标题栏 `M` 即可切换 Markdown 预览，支持标题、段落、无序/有序列表、`- [ ]` 清单、引用、代码块与分隔线。
- 待办面板提供「全部 / 今天 / 逾期 / 重要 / 已完成」五个看板，并支持截止日期、提前提醒与重要标记。

### 3. 更低内存占用，数据完全兼容
- 随记模块改由原生 Rust/Slint 管线渲染，替代 WebView2，显著降低常驻内存与首开延迟，数据仍读写原有随记/待办存储。
- 16 语种继续复用同一套文案源；原生模块不可用时自动回退到此前的 WebView2 实现，不影响升级回滚。

---

## 升级方式

- **应用内一键升级（安装版与绿色便携版均支持）**：打开 `设置 -> 洞察与关于 -> 关于 -> 检查更新`（或点击系统托盘更新提示条）一键下载并自动完成原地升级，完整保留全部配置、自定义快捷键、剪贴板历史、工作区快照与离线模型；
- **标准安装版手动覆盖**：下载下方 `Tools3000-v1.6.45-Setup.exe` 直接运行覆盖安装；
- **绿色便携版手动覆盖**：下载 `Tools3000-v1.6.45-win-x64-portable.zip` 解压覆盖程序目录（保留 `data/` 目录配置与数据）；
- **Scoop 用户**：在终端执行 `scoop update tools3000`。
