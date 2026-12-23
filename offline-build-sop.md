# Tools3000 离线定制版 · 发版构建 SOP（供其他 AI 平台执行）

> 目标：官方 Tools3000 每出一个新版本后，把该版本同步到本 fork 的离线定制分支，重新打离线补丁、跑通云端 CI，最终交付 **Windows x64 绿色便携版 ZIP（内含 Tools3000.exe）** 与安装版 EXE。

---

## 0. 背景与关键事实（务必先读）

| 项 | 值 |
|---|---|
| 官方仓库 | `https://github.com/yuan278501381/tools3000` |
| 本 fork 仓库 | `https://github.com/7746351/Tools3000` |
| 离线分支命名 | `fork/offline-only-<版本号>`，例如 `fork/offline-only-1.7.12` |
| 版本号来源 | 仓库根目录 `VERSION` 文件（纯文本，形如 `1.7.12`） |
| 云端构建方式 | GitHub Actions，工作流 `.github/workflows/release.yml` |
| 构建产物 | 一个外层 zip artifact，内含 3 个文件（见第 6 节） |
| 离线定制的实现 | 已固化在源码里，通过 `TOOLS3000_OFFLINE_BUILD` 宏条件编译控制（CMake option 默认 `ON`） |

**离线定制的核心含义**：彻底移除所有外网通道，包括——
- 版本更新检查 / 匿名统计上报
- 云备份（WebDAV / S3）与在线问题反馈
- OCR / AI 修图模型的远程下载（仅保留本地导入）
- 免 Key 公共翻译（Edge / Google / Bing）与网页搜索外跳
- 保留：SnowShot / PP-OCRv6 本地 OCR 后端、本地文件夹加密备份、自有 API / 本地模型翻译

---

## 1. 前置条件（环境自检）

执行者需要具备：

1. **GitHub CLI `gh` 已登录**，且账号对 fork `7746351/Tools3000` 有 push 权限。
   ```bash
   gh auth status
   ```
2. **git** 可用，且能访问 github.com。
3. **网络**：能访问 `api.github.com`（拉 artifact）与 `*.blob.core.windows.net`（下载 artifact 实体文件）。
4. 可选但推荐：能本地跑 Node.js（用于静态门禁预检，非必需，云端 CI 也会跑）。

> 如果执行平台是 Linux/macOS，全程只需 `git` + `gh` + `curl` + `unzip`，无需安装 Windows 编译工具链——真正的编译在 GitHub Actions 的 `windows-latest` runner 上完成。

---

## 2. 阶段一：确认官方新版本

1. 查询官方最新 tag：
   ```bash
   gh api repos/yuan278501381/tools3000/releases/latest --jq '.tag_name'
   # 或列出所有 tag
   gh api repos/yuan278501381/tools3000/tags --jq '.[].name' | head -20
   ```
2. 记下目标版本号，例如官方出了 `v1.7.13`，则目标离线版本为 `1.7.13`，新分支名为 `fork/offline-only-1.7.13`。

---

## 3. 阶段二：创建离线分支并同步官方代码

```bash
# 克隆本 fork（若已有则跳过）
git clone https://github.com/7746351/Tools3000.git
cd Tools3000

# 以"上一个离线分支"为基线创建新分支
# 假设上一个版本是 1.7.12，官方新版本是 1.7.13
git fetch origin fork/offline-only-1.7.12
git checkout -b fork/offline-only-1.7.13 origin/fork/offline-only-1.7.12

# 拉取官方仓库
git remote add upstream https://github.com/yuan278501381/tools3000.git
git fetch upstream --tags

# 合并官方新 tag（关键步骤，会产生冲突，见下方处理）
git merge v1.7.13
```

### 3.1 解决合并冲突的核心原则

合并官方新代码时，冲突点主要集中在「离线定制与官方新功能冲突」的地方。**冲突解决必须坚持以下方向**：

1. **保留所有 `#ifdef TOOLS3000_OFFLINE_BUILD ... #endif` 条件编译块**，不要删。
2. **保留离线专用文件**：
   - `src/ocr/DeepOcrEngineOffline.cpp`
   - `third_party/snowshot_ocr/`、`third_party/lw_ppocr/`
3. **保留 `CMakeLists.txt` 中的离线开关**：
   ```cmake
   option(TOOLS3000_OFFLINE_BUILD "..." ON)
   ...
   if(TOOLS3000_OFFLINE_BUILD)
     add_compile_definitions(TOOLS3000_OFFLINE_BUILD=1)
   endif()
   ```
4. 官方**新增的联网功能**，若离线版需要屏蔽，在对应位置补 `#ifdef TOOLS3000_OFFLINE_BUILD` 分支（参考现有文件的写法）。

> 提示：若官方版本跨度大、冲突极多，宁可「分段 merge + 逐文件人工核对」，也不要 `-X theirs` / `-X ours` 一把梭，否则会丢离线补丁。

---

## 4. 阶段三：更新版本号

```bash
# 根目录 VERSION 文件写入新版本（不带 v 前缀）
echo "1.7.13" > VERSION
```

同时检查 `Cargo.toml` 的 `[workspace.package].version` 是否也是新版本（Rust 侧版本），不一致则改为一致。

---

## 5. 阶段四：适配离线定制的测试（最容易失败的一步）

官方每版会新增设置项/功能，**离线版若删除了对应设置项，其 schema 契约单测就会失败**（历史上出现过 `gen-update-mirror must exist in schema` 失败）。

### 处理流程

1. 定位失败测试：
   - 看 CI 日志中 `FAILED` / `panicked at` 附近信息。
   - 常见位置：`src/ui_shared/settings_model/src/schema_tests.rs`。
2. 若失败原因是「离线版不存在某个官方新增设置项」，**删除该设置项对应的整段测试函数**（不是改 schema 去迁就它）。
3. 同步删除 `src/ui_shared/settings_model/src/schema.rs` 里离线版不应出现的 `def_*!` 条目（如果官方把它加了进来）。

### 本地预检（可选但强烈推荐，能省一次 CI 往返）

```bash
# 静态门禁（Node.js 20+）
node scripts/gates/run-static-gates.mjs
```

若本地无 Rust/Windows 环境，跳过 cargo test，直接推到云端让 CI 跑并看结果。

---

## 6. 阶段五：触发云端构建

`release.yml` 的触发方式：
- **push 触发**：`on.push.branches` 里写死了 `fork/offline-only-1.7.12`，换新分支后需先改这一行为新分支名（否则 push 不触发）。
- **手动触发（推荐，不改工作流）**：`workflow_dispatch`，用 `gh` 指定 ref 触发：

```bash
# 1) 提交所有改动并推送新分支
git add -A
git commit -m "sync: 同步官方 v1.7.13 并适配离线定制"
git push -u origin fork/offline-only-1.7.13

# 2) 手动触发（ref 指向新分支；不传 version 会自动读 VERSION）
gh workflow run release.yml \
  --repo 7746351/Tools3000 \
  --ref fork/offline-only-1.7.13 \
  -f version=1.7.13 \
  -f arch=x64 \
  -f signing_policy=github-attestation \
  -f publish_release=false
```

> 注意：`publish_release` 保持 `false`（离线版只取 artifact 交付，不发布公开 GitHub Release）。

### 监控 CI

```bash
gh run list --repo 7746351/Tools3000 --branch fork/offline-only-1.7.13 --limit 3
gh run watch <RUN_ID> --repo 7746351/Tools3000
```

失败时抓日志定位：
```bash
gh run view <RUN_ID> --repo 7746351/Tools3000 --log-failed | tail -100
```

**参考时长**：全新依赖（vcpkg 无缓存）约 2~2.5 小时；有缓存约 1~1.5 小时。不要因耗时误判为卡死。

---

## 7. 阶段六：下载并校验产物

### 7.1 找到成功 run 的 artifact

```bash
gh api repos/7746351/Tools3000/actions/runs/<RUN_ID>/artifacts \
  --jq '.artifacts[] | {id,name,size_in_bytes,expired}'
```
artifact 名形如 `Tools3000-v1.7.13-x64-test-signing`，大小约 256 MB。

### 7.2 下载（注意：单线程直连很慢，用多段并行）

```bash
ART_ID=<artifact_id>
TOKEN=$(gh auth token)
URL=$(curl -s -o /dev/null -w '%{redirect_url}' \
  -H "Authorization: Bearer $TOKEN" \
  "https://api.github.com/repos/7746351/Tools3000/actions/artifacts/$ART_ID/zip")

TOTAL=$(curl -sIL "$URL" | awk 'tolower($1)=="content-length:"{v=$2} END{gsub(/\r/,"",v);print v}')
echo "TOTAL=$TOTAL"

N=24
CHUNK=$(( (TOTAL + N - 1) / N ))
mkdir -p dl/parts
export URL
for i in $(seq 0 $((N-1))); do
  S=$((i*CHUNK)); E=$((S+CHUNK-1)); [ $E -ge $TOTAL ] && E=$((TOTAL-1))
  echo "$i $S $E"
done > dl/ranges.txt

dl_one(){ i=$1; s=$2; e=$3; f="dl/parts/part_$(printf %02d $i)";
  for t in 1 2 3 4 5; do
    curl -sL -H "Range: bytes=$s-$e" "$URL" -o "$f"
    [ "$(stat -c%s "$f")" = "$((e-s+1))" ] && return 0
  done; return 1; }
export -f dl_one

cat dl/ranges.txt | xargs -P 24 -n 3 bash -c 'dl_one "$@"' _

cat dl/parts/part_* > dl/artifact.zip
[ "$(stat -c%s dl/artifact.zip)" = "$TOTAL" ] && echo MERGE_OK
```

### 7.3 解压并校验

```bash
unzip -q dl/artifact.zip -d dl/ext
cat dl/ext/SHA256SUMS.txt          # 应列出 Setup.exe 与 portable.zip 两行及各自 SHA-256
cd dl/ext
sha256sum Tools3000-v1.7.13-win-x64-portable.zip   # 与 SHA256SUMS.txt 比对，必须一致
unzip -t Tools3000-v1.7.13-win-x64-portable.zip | tail -1   # 应显示 No errors detected
unzip -l Tools3000-v1.7.13-win-x64-portable.zip | grep Tools3000.exe   # 确认内含主程序
```

### 7.4 最终交付物

| 文件 | 说明 |
|---|---|
| `Tools3000-v1.7.13-win-x64-portable.zip` | **绿色便携版**，解压后直接运行 `Tools3000.exe`（用户主诉求） |
| `Tools3000-v1.7.13-Setup.exe` | 安装版（可选） |
| `SHA256SUMS.txt` | 两份产物的 SHA-256 校验值，交付时一并给出 |

---

## 8. 阶段七（可选）：部署公开下载页

如需像历史版本一样提供公开下载链接，将 `portable.zip`（和可选 `Setup.exe`）部署到静态下载站，并把站点访问策略设为公开（public）。这一步依赖部署平台，若执行平台无该能力可跳过，直接以文件 + SHA-256 交付。

---

## 9. 常见坑速查

1. **CI 单测失败 `xxx must exist in schema`**：离线版删了官方新增设置项，删掉对应测试函数即可（见第 5 节）。
2. **push 后 CI 不触发**：`release.yml` 的 `on.push.branches` 写死了旧分支名，要么改它，要么用 `gh workflow run --ref` 手动触发。
3. **artifact 下载 0 字节 / 极慢**：微软 blob 直连慢，必须用上面多段 Range 并行下载。
4. **`publish_release=true` 被拒**：test-signing / 非 main 分支都不允许发公开 Release，离线交付走 artifact，保持 `false`。
5. **合并冲突丢离线补丁**：重点核对 `#ifdef TOOLS3000_OFFLINE_BUILD` 块、`CMakeLists.txt` 离线开关、`src/ocr/DeepOcrEngineOffline.cpp`、`third_party/snowshot_ocr` 与 `third_party/lw_ppocr` 是否还在。

---

## 附：本次会话已验证的关键结论（供参考，避免重复踩坑）

- 编译必须 **Visual Studio 2022（MSVC v143）**，VS2019 不行（源码用了 `std::format`/`std::jthread` 等 v142 不支持的 C++20 特性）。
- 官方仓库 = `yuan278501381/tools3000`；fork = `7746351/Tools3000`。
- v1.7.11 的离线便携版已在之前构建完成并部署（SHA-256 `c68e155c...`），可作为回归对照。
- 本 SOP 面向「云端 CI 构建」，执行平台无需装 Windows 工具链。
