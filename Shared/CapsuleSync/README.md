# CapsuleSync：胶囊的云盘文件夹同步

把 macOS 的 [`CapsuleCloudSync.swift`](../../Sources/RimeBuffer/CapsuleCloudSync.swift) 同步引擎移植成可移植的 C++17，供 Linux 和 Windows 使用。几台电脑用各自的云盘程序共享一个文件夹，读写的文件与 Mac 完全相同。规则以 Swift 源码为准；改动其中一边时，另一边和 `fixtures/` 要一起改。

只依赖标准库与 nlohmann::json。没有线程、定时器、窗口和网络。

## 用法

```cpp
PosixFiles files;                                          // Windows 自己实现 Files
const auto root = ValidateRoot(chosen, rules, files);      // 用户选文件夹时
const auto id = Engine::PrepareLibrary(root, files);       // 只在选文件夹时调用，保存 id
Engine engine({capsule_root, root, StatePath(state_dir, id), id}, files, hooks);
const auto result = engine.Synchronize();                  // 在工作线程里，会阻塞
```

错误只有 `Failure`，`code` 是类型，`what()` 是给用户看的中文。`Conflict` 表示同步途中文件又变了，1 秒后重试。

平台负责：保存所选文件夹和 `id`；监视文件夹；定时。Mac 的节奏是启动后 20 秒一次、之后每 60 秒一次，云端变化后 0.75 秒、本机变化后 0.5 秒。启动时直接调用 `Synchronize`，不要先调用 `PrepareLibrary`：云盘没有挂载时，后者会在空目录里新建一个库。

## 文件

| 文件 | 内容 |
|---|---|
| `capsule_sync.hpp` | 全部公开接口 |
| `posix_files.*` | Linux 的 `Files`；测试也用它 |
| `engine.cpp` | 一次同步的全部判断 |
| `library.*` | 本机胶囊目录：读取、写入、删除、留存 |
| `codec.*` | 词条格式、媒体名、云盘程序的副本名 |
| `text.*`、`grapheme_table.hpp` | JSON、UUID、SHA-256、日期、字符数。字符表由 Swift 6.4 生成 |

## 不能丢的规则

- 两边都改：云端先接受的那份留下，另一份进 `v1/conflicts/<id>/`。时钟不参与判断。
- 删除是永久的（`v1/tombstones/`）。删除前改过的内容先留存；云端已有更新的版本时，恢复那一版并记下删除意图。
- 每次写云端都带一串版本印记 `sync_lineage`。自己的版本不在串里，说明被没见过它的设备覆盖，先留存再下载。
- 媒体不可用时，含本机路径的文档只留在本机 `conflicts/`，云端只得到一条说明。
- 状态文件最后才写。中途断电后再跑一次会接着做完，最多多留一份副本。

## 与 Mac 不同

- 本机词条存在但读不出来（空文件、过大、硬链接、没有权限、格式损坏），或已改成只在本机的类型：不算删除，保持原样，读不出来的计入 `skipped`。Mac 1.2.2 会当作删除并传给其他设备。
- 云端有文件读不出来：只跳过这一条，其余照常同步，计入 `damaged`。这时云端列表不完整，所以不产生新的删除，等文件修好或移走后再判断；已有删除记录的照常执行。Mac 1.2.2 会整次停下，`tests/` 里的 `kGoesOn` 列出这些情形。
- 媒体校验不符、没有权限读取：只影响它自己的词条。
- `Synchronize` 只打开已有的库：文件夹里没有库标记就报 `Unavailable`，不管有没有状态文件。只有 `PrepareLibrary`（用户选择文件夹时）会新建。Mac 1.2.2 会重建标记。
- `v1/conflicts/` 里的无关文件不理会，也不计数。文件名不是有效 UTF-8 的，和其他认不出的文件一样处理。
- `CompletionMessage` 会写出一个有问题的文件名；全部名字在 `skipped_files` 和 `damaged_files`（各最多 20 个）。
- 新装设备上没动过的预置词条直接让位，不留冲突副本。
- `.nextcloud`、`.partial`、`.tmp` 等“还在路上”的文件，以及 `IsPlaceholder` 为真的文件：等待，计入 `deferred`。
- 媒体名另外拒绝反斜杠、冒号和控制字符；云端与本机词条拒绝硬链接。
- 本机 `entries/` 里不是 UUID 命名的文件跳过，Mac 会停下报错。
- 字符数按字素簇计算，未实现印度系文字的连写规则（GB9c），只影响标题 256 字和正文 262144 字的上限。可用 `Hooks::characters` 换成 ICU。

## 适配 Linux 的本机格式

目录结构与 Mac 相同。差别只有 `capsule_linux_asset`：保存过的附件在 `assets/<sha256>.asset`。上传时从那里取内容，按原路径的扩展名命名，并去掉这一行，Mac 看到的是普通图片或 PDF。下载的媒体存成 `assets/<sha256>.<扩展名>`。引擎会在胶囊目录里新增 `conflicts/` 和 `content-library-v1.json`，与 Mac 同名。

## 测试

```sh
cmake -S Shared/CapsuleSync -B build && cmake --build build && ctest --test-dir build
```

`fixtures/` 是 Mac 的 Swift 源码（单独编译）给出的答案，内容全部虚构：

- `documents.json`：词条、文件头、日期、字符数、副本名。
- `scenarios.json`：两三台设备的操作步骤，每次同步的计数和全部文件的校验和。名字以 `smoke` 开头的对应 `CapsuleCloudSyncSmoke.swift`。
- `mac-library.json`：Mac 写出的云端文件夹、本机目录和状态文件。
