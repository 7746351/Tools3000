# Tools3000 v1.6.45 Release Notes | 官方正式版发布说明

**[English](#english-release-highlights)** · **[简体中文说明](#本次重点更新与体验改进)** · **[Upgrade / 升级方式](#升级方式)**

---

## English Release Highlights

Welcome to **Tools3000 v1.6.45** (compared against **v1.6.44**). This release eliminates the silent exit crash triggered by Windows 11 sleep / screen-off and fullscreen game resolution switches, delivers a cleaner and more responsive Clipboard History panel, optimizes file & content search for mechanical hard drives without slowing down SSDs, and rebuilds Notes & To-dos as a native, SideNote-style desktop experience:

1. **Fixed Silent Auto-Exit on Windows 11 Sleep / Lid Close / Screen-Off & Fullscreen Games** *(Thanks to [@xgeed](https://github.com/xgeed) in [#212](https://github.com/yuan278501381/Tools3000/issues/212))*
   - Resolved a critical re-entrancy crash in the background gesture overlay whenever display resolution, DPI scaling, or monitor topology changed—such as closing/opening a Windows 11 laptop lid, entering/waking from Modern Standby screen-off, hot-plugging monitors, or launching/exiting exclusive fullscreen games.
   - Added invalid display geometry protection during screen-off (`0x0` virtual desktop) and unified exception containment across resident system callbacks, keeping Tools3000 rock-solid through sleep cycles, multi-monitor transitions, and gaming sessions.

2. **Clipboard History: Preview Toggle, Compact Minimal Mode & Shortcut Fixes** *(Thanks to [@xyswordzoro](https://github.com/xyswordzoro) in [#199](https://github.com/yuan278501381/Tools3000/issues/199))*
   - Added dedicated top-bar toggles to **show/hide the preview pane** and enter **Minimal Mode** (search box and list only), lowered the minimum panel width to **380 px** (also synced in Settings), streamlined the top bar, and automatically collapsed the custom group bar when no custom groups exist.
   - Fixed rapid back-to-back hotkey reopening after closing the panel, and resolved in-window shortcut issues across unfocused and Chinese IME states (`Enter` / `Shift+Enter`, `Alt+1..9` including numpad keys, `Ctrl+F`, `Ctrl+P`, `Ctrl+A`, `Home`/`End`/`Delete`).

3. **HDD-Friendly File & Content Search (Zero SSD Impact) & Smoother Search Residency** *(Thanks to [@hackwu-55](https://github.com/hackwu-55) and [@idesign2018](https://github.com/idesign2018) in [#198](https://github.com/yuan278501381/Tools3000/issues/198))*
   - Mechanical hard drives (HDD) now automatically use background I/O priority, per-physical-disk serialized indexing, and directory-clustered sequential reads during content search to minimize seek thrashing, while SSDs stay at full multi-threaded speed with zero throttling.
   - Widened SSD incremental USN catch-up headroom to 32 MiB to avoid unnecessary full rescans, disabled 25-second auto-suspend when **Keep Search Window Resident** is enabled (and relaxed suspend delays by memory tier/media), and eased background live-refresh polling while typing. The search service remains strictly on-demand at boot.

4. **Notes & To-dos Rebuilt as Native Desktop Stickies**
   - A floating note tab sits on the right screen edge: left-click opens the panel, right-click creates a new note instantly.
   - Every note is its own always-on-top desktop window that stays out of the taskbar, keeps its own position and size, and works across monitors. Drag a note to the left or right screen edge to dock it as a bookmark tab; tabs are sorted into slots and can be expanded back with one click.
   - Graphite, Cloud, Rain and Amber themes apply to the entry, the panel and every note at once. Ruled-paper background is optional; note text stays plain-text editable while a one-click `M` toggle renders Markdown headings, lists, checklists, quotes, fenced code blocks and dividers.
   - The panel includes an at-a-glance to-do board (All / Today / Overdue / Important / Done) with due date, remind-before and important markers. Deleting a note still goes through the recycle bin, exactly as before.
   - The module now renders through the native Rust/Slint pipeline instead of WebView2, cutting resident memory and startup latency while reusing the exact same notes/todos store. All 16 UI languages reuse the existing single-source catalogs; if the native module is unavailable, Tools3000 falls back to the previous WebView2 implementation automatically.

**Upgrade**: This offline build does not include in-app update checks or cloud services. Download the v1.6.45 installer or portable archive and overwrite the program directory; your `data/` folder, settings, clipboard history and offline OCR models are preserved.

---

## 本次重点更新与体验改进

欢迎升级至 **Tools3000 v1.6.45**（以已正式发布的 **v1.6.44** 为对比基线）。本次更新重点根治了休眠息屏与全屏游戏下的静默自动退出问题，并集中升级了历史剪贴板精简布局与快捷键体验、机械硬盘搜索专项减负，同时把「随记 / 待办」重做为侧笺式的原生桌面便签：

### 1. 根治 Windows 11 息屏/合盖/睡眠及全屏游戏时的自动退出问题（感谢 [@xgeed](https://github.com/xgeed) 反馈 [#212](https://github.com/yuan278501381/Tools3000/issues/212)）
- 彻底修复笔记本合盖/开盖息屏、休眠唤醒、外接屏热插拔以及玩全屏游戏切换分辨率/刷新率时，鼠标手势覆盖层因显示拓扑与 DPI 变更重入触发系统回调异常，进而导致 Tools3000 无声退出的问题。
- 为息屏无有效显示输出瞬间补齐安全几何保护，并全面加固常驻系统窗口与事件回调的防崩溃防线，大幅提升长期后台驻留、频繁睡眠唤醒及全屏游戏场景下的稳定性。

### 2. 历史剪贴板精简进化与全套窗内快捷键修复（感谢 [@xyswordzoro](https://github.com/xyswordzoro) 反馈 [#199](https://github.com/yuan278501381/Tools3000/issues/199)）
- 顶部工具栏新增**显隐预览面板**按钮与**一键简洁模式**（仅保留搜索栏与历史列表），窗口最小宽度放宽至 **380 px**（同步更新设置页尺寸下限）；未创建自定义分组时自动收起分组栏，界面更紧凑清爽。
- 彻底修复关闭剪贴板后短时间内连续按快捷键无法再次呼出的问题；全面修复 `Enter` / `Shift+Enter`、`Alt+1..9`（含小键盘数字键）、`Ctrl+F`、`Ctrl+P`、`Ctrl+A`、`Home`/`End`/`Delete` 在无焦点或中文输入法状态下的窗内快捷键异常。

### 3. 机械硬盘（HDD）搜索专项减负（SSD 零影响）与搜索响应优化（感谢 [@hackwu-55](https://github.com/hackwu-55) 与 [@idesign2018](https://github.com/idesign2018) 反馈 [#198](https://github.com/yuan278501381/Tools3000/issues/198)）
- 自动识别物理磁盘介质：机械硬盘分区自动启用低优先级后台 I/O、同盘串行扫描与按目录聚簇顺序读取，显著降低机械盘建索引和正文内容检索时的磁头抖动；固态硬盘（SSD）全程满血并发，零性能损耗。
- 放宽 SSD 增量日志追踪上限至 32 MiB 以减少不必要全盘重扫；开启「搜索窗口常驻秒开」后不再 25 秒自动冻结渲染进程，并放宽搜索页文件变化自动刷新轮询频率与打字退避，搜索与切换更跟手。搜索服务继续严格保持按需启动，绝不拖慢开机。

### 4. 随记 / 待办改为原生桌面便签
- 屏幕右缘常驻一个便签入口：左键展开待办面板，右键立即新建一张便签。
- 每张便签都是独立的桌面浮窗，始终置顶、不占任务栏，位置和大小各自独立，支持多显示器。把便签拖到屏幕左/右边缘会自动吸附成书签条，多张按槽位整齐排列；点 `›` 一键展开，点 `−` 重新收起。
- 提供石墨、云纸、雨蓝、暖黄四套主题，入口、面板、便签一处切换全局同步。便签横线纸背景可随时开关；正文保持纯文本编辑，点标题栏 `M` 即可切换 Markdown 预览，支持标题、段落、无序/有序列表、`- [ ]` 清单、引用、代码块与分隔线。
- 待办面板提供「全部 / 今天 / 逾期 / 重要 / 已完成」五个看板，并支持截止日期、提前提醒与重要标记；删除仍沿用原有回收站软删除，不改变既有数据。
- 随记模块改由原生 Rust/Slint 管线渲染，替代 WebView2，显著降低常驻内存与首开延迟，数据仍读写原有随记/待办存储。16 语种继续复用同一套文案源；原生模块不可用时自动回退到此前的 WebView2 实现。

---

## 升级方式

- **离线版不包含在线检查更新、云备份与反馈入口**，请下载 v1.6.45 对应的安装包或便携压缩包，直接覆盖程序目录即可；
- 覆盖时保留 `data/` 目录，即可完整保留配置、自定义快捷键、剪贴板历史、随记/待办数据与离线 OCR 模型；
- 如从旧版本升级，建议先退出托盘中的 Tools3000，再执行覆盖。
