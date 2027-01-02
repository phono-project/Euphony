# Euphony

Euphony 是适用于 Windows 10（1903+）和 Windows 11 的中文输入法，支持全拼和七种双拼方案。输入时同时提供词典候选和结合上文生成的整句候选，支持逐词选择或整句输入。

Euphony is a Chinese input method for Windows 10 (1903+) and Windows 11, supporting Pinyin and seven Shuangpin schemes. It offers dictionary candidates alongside sentence candidates generated from preceding text, so you can select words individually or commit a whole sentence.

## 安装包安装 / Installer installation

从 [GitHub Releases](https://github.com/phono-project/Euphony/releases) 下载 `Euphony-<version>-windows-x64-setup.exe` 并运行安装向导。安装器支持 Windows 10（1903+）和 Windows 11 x64，自动注册 x64 与 x86 输入法，添加开始菜单设置入口及 Windows「已安装的应用」卸载入口。安装和卸载不调用 PowerShell。

Download `Euphony-<version>-windows-x64-setup.exe` from [GitHub Releases](https://github.com/phono-project/Euphony/releases) and run the wizard. It supports Windows 10 (1903+) and Windows 11 x64, registers the input method for x64 and x86 applications, and adds Start menu settings and Windows Installed apps uninstall entries. Installation and removal do not invoke PowerShell.

安装需要管理员权限，请使用准备使用输入法的同一 Windows 账户批准提权。安装前保存输入内容，退出旧设置窗口及托盘中的 Euphony。安装后按提示重启；未提示重启时，注销再登录。按 `Win+Space` 选择 Euphony，从开始菜单打开 **Euphony Settings**。设置需要下方链接的 WebView2 Runtime。整句候选的模型可以在设置页点击「下载推荐模型」获取，也可以继续按下方说明手动下载和配置。

Administrator privileges are required; approve elevation under the Windows account that will use Euphony. Save any composition and exit the old settings window and Euphony tray first. Restart if prompted; otherwise sign out and back in. Select Euphony with `Win+Space` and open **Euphony Settings** from Start. Settings require the WebView2 Runtime linked below. Use “下载推荐模型” in Settings for a guided download, or keep using the manual setup below.

更新时直接运行新版本安装包，沿用原目录。卸载时先退出设置和托盘程序，在 Windows「已安装的应用」中卸载 Euphony，然后重启以释放应用载入的 TSF DLL。配置、学习数据和单独下载的模型保留。

To update, run the new installer over the existing directory. To uninstall, exit settings and the tray, remove Euphony through Windows Installed apps, then restart to unload TSF DLLs. Preferences, learned vocabulary, and separately downloaded models are retained.

从便携版切换时，先按下方便携版步骤卸载注册、注销再登录，再运行安装包。phono-core 始终使用当前安装目录中的自带版本。若旧配置中的词库或 KenLM 路径指向便携目录，请在「默认词典配置」中改为新安装目录内的 `data/libime.tsv` 和 `data/zh_CN.lm`，再删除旧目录。

To switch from portable, unregister it using the removal steps below, sign out and back in, then run the installer. phono-core always loads from the current installation. If saved dictionary or KenLM paths point to the portable directory, change them under the collapsed default dictionary settings to `data/libime.tsv` and `data/zh_CN.lm` in the new installation before deleting the old directory.

## Portable 包安装 / Portable package installation

同时提供 portable ZIP 包，以下步骤适用于便携包；便携包仍需运行注册命令，将输入法添加到 Windows。

A portable ZIP package is also available; the steps below apply to that package. The portable package still requires a registration command to add the input method to Windows.

从 [GitHub Releases](https://github.com/phono-project/Euphony/releases) 下载 `Euphony-<version>-windows-x64.zip`，解压到准备长期保留的目录。需要 64 位 Windows，可在 x64 和 x86 应用中使用。整句候选使用的 Phono 模型需单独下载，见下方模型配置。

Download `Euphony-<version>-windows-x64.zip` from [GitHub Releases](https://github.com/phono-project/Euphony/releases) and extract it to a directory you will keep. It requires 64-bit Windows and supports both x64 and x86 applications. Download the Phono model for sentence candidates separately, as described below.

设置程序需要 [Microsoft WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section)，若尚未安装，请先安装。

Settings require the [Microsoft WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section). Install it first if it is missing.

保存正在输入的内容，关闭旧设置窗口。在当前 Windows 账户的管理员 PowerShell 中进入解压目录，执行以下命令。更新也使用同一安装入口，无需先卸载。

Save any composition in progress and close the old settings window. Open an administrator PowerShell under your current Windows account, enter the extracted directory, and run the command below. Updates use the same installation entry point without prior uninstallation.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\manage.ps1 Install
```

安装完成后注销 Windows，再登录，使应用重新载入新版 TSF DLL。随后在普通 PowerShell 中打开设置，用 `Win+Space` 选择 Euphony。将解压目录作为安装目录保留。

After installation, sign out of Windows and sign back in so applications reload the updated TSF DLLs. Then open settings from a normal PowerShell and select Euphony with `Win+Space`. Keep the extracted directory as your installation directory.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\manage.ps1 Settings
```

## 模型配置 / Model setup

在设置中点击「下载推荐模型」。设置页会先复用校验通过的本地副本。需要下载时，程序先测试系统 `tar.exe` 能否解压 ZIP/Zstandard。测试通过后优先从 Hugging Face 下载模型，失败时尝试 ModelScope。词典优先从本次模型下载成功的来源获取。部分旧版 Windows 的 `tar.exe` 不支持此格式，遇到提示时请按下方说明手动配置。

Click “下载推荐模型” in Settings to reuse a verified local copy or download the recommended packages. Before downloading, Euphony checks whether Windows `tar.exe` can extract ZIP/Zstandard files. It tries Hugging Face first for the model and falls back to ModelScope. For the dictionary, it tries the source that delivered the model first. If the extraction check fails, use the manual steps below. Some older Windows builds lack the required extraction support.

程序校验压缩包的 SHA-256 和解压后的文件清单，将模型和基础词典分别保存在 `%LOCALAPPDATA%\Euphony\models\<revision>` 下的 `model` 和 `base` 目录，随后不再保留 ZIP。首次配置只补全空缺的路径，保留已有模型路径、召回词典列表和模型开关。下载失败不会更改配置。

Euphony checks each archive’s SHA-256 and verifies the extracted files against their manifests. It keeps the extracted `model` and `base` folders under `%LOCALAPPDATA%\Euphony\models\<revision>` and removes the ZIP files. First-time setup fills in missing paths and preserves existing model paths, dictionary lists and the model switch. Download failures leave settings unchanged.

**手动配置**　从 [ModelScope](https://modelscope.cn/models/afirelily/Phono-P2C) 或 [Hugging Face](https://huggingface.co/afirelily/Phono-P2C) 下载以下两个包，使用支持 ZIP/Zstandard 的工具分别解压到独立目录。旧版 v2.2 模型仍需使用旧版 Euphony。

**Manual setup**　Download the two archives from either mirror and extract them to separate directories using a ZIP/Zstandard-capable tool. Keep the previous Euphony release for v2.2 models.

- 模型 / Model — `models/phono-model-beta01-rvq96-3.zip`
- 基础词典 / Base dictionary — `dictionaries/phono-dict-base-v3-3.zip`

在设置中选择「模型目录」，将基础词典添加到「模型召回词典」，启用模型并保存。两个目录的根部都应有 `manifest.json`。可按行添加、调整或移除兼容词典，留空关闭静态召回。束宽默认为 3，可调范围为 1–256。加载失败时仍可使用传统候选。原地更新文件后可点击「重新加载已保存的模型与词典」。模型和召回词典独立于安装包，升级保留用户设置和学习记录。

Choose the model folder under “模型目录”, add the base dictionary under “模型召回词典”, enable the model and save. Each folder must directly contain `manifest.json`. List compatible dictionaries in order, one per line, or clear the list to disable static retrieval. Beam size defaults to 3 and accepts 1–256. Traditional candidates remain available on load failure. Use “重新加载已保存的模型与词典” after replacing files in place. Packages are installed separately. Upgrades preserve preferences and learning records.

## 使用 / Usage

输入拼音时，词典候选立即出现，模型整句候选随后显示。选择词典候选可继续逐词选择；选择模型候选提交整句。开始浏览候选后，该轮候选列表保持不变。

Dictionary candidates appear immediately while typing, followed by model sentence candidates. Choose dictionary entries to continue word by word, or a model candidate to commit a sentence. Once you start browsing candidates, the list stays unchanged for that composition.

支持全拼及小鹤、自然码、微软、紫光、智能 ABC、中文之星、拼音加加七种双拼。

Pinyin and seven Shuangpin schemes are supported: Xiaohe, Natural Code, Microsoft, Purple Light, Smart ABC, Chinese Star, and Pinyin Jiajia.

| 按键 / Key | 操作 / Action |
| --- | --- |
| 数字 / Number keys、Space | 选择候选 / Select a candidate |
| `=`、`+`、Tab、PageDown | 下一页 / Next page |
| `-`、`_`、Shift+Tab、PageUp | 上一页 / Previous page |
| ↑ / ↓ | 移动候选选择 / Move candidate selection |
| ← / →、Home / End | 编辑拼音光标 / Move the pinyin cursor |
| Backspace / Delete | 删除或退回逐词选择 / Delete or return to word selection |
| Enter / Escape | 提交 / 取消 / Commit / Cancel |
| 单独 Shift 或 Ctrl+Space / Shift alone or Ctrl+Space | 中英切换，切换英文时提交原始输入 / Toggle Chinese and English; commit raw input when entering English |
| Ctrl+, | 全半角切换 / Toggle full-width and half-width input |

英文词典内置 370,105 个词条。输入和候选词默认都至少需要 6 个字母，完整输入与词条的莱文斯坦距离默认不超过 1（0 表示仅精确匹配）。精确匹配优先，其余按词频排列，默认使用淡黄色背景。在「默认词典配置」中可调整词典路径、最短长度和最大编辑距离。

The bundled English dictionary contains 370,105 words. Both the input and candidate words default to a minimum of 6 letters. The default maximum full-word Levenshtein distance is 1 (0 accepts exact words only). Exact words rank first, followed by frequency-ranked eligible words, with a pale yellow background. Its path, minimum length and maximum edit distance are under the default dictionary settings.

### 候选窗 / Candidate window

「候选窗固定在输入起点」和「等待模型结果再更新候选」默认开启。前者让候选窗跟随本次输入的起点，关闭后跟随光标。后者仅在模型就绪且正在推理时生效。默认等待 80 毫秒（可调范围 10–1000 毫秒），超时先显示当前词典候选。等待期间拼音照常更新，旧候选不可点击，快速按空格或数字键按当前输入选词，不计入学习。

The popup follows the start of the composition by default. Turn off anchoring to follow the caret. When a ready model is computing, the candidate list waits up to 80 ms by default (adjustable from 10 to 1000 ms) before showing provisional results. This delay can be disabled. Preedit updates immediately. While waiting, old rows cannot be clicked. Space and number keys select from the current input without learning.

### 候选排序与配色 / Ranking and colors

上屏文字和消耗的输入长度相同时，候选合并，各来源只计分一次。默认模型 100、用户词 40、英文 20、传统词典 0。在「候选排序权重」中可调整。平分时依次参考用户词频、模型、英文、非精确用户词和传统词典的内部顺序。升级时，原先开启的用户词前置和英文词前置分别转换为 140 和 120。

模型与用户词同时命中时默认显示桃红色。可在「多来源候选配色」中为每种组合分别设置亮色和暗色。传统词典不改变底色。高亮后按 Delete 只删除匹配的用户记录，重新生成时模型或传统词典仍可能给出同一个词。

Candidates merge when they commit the same text and consume the same amount of input. Each source contributes its weight once. Defaults are 100 for model, 40 for user, 20 for English and 0 for traditional. Adjust them under 候选排序权重. Ties use user frequency, model order, English order, lower-priority user matches and traditional order, in sequence. Existing user-first and English-first preferences migrate to weights of 140 and 120 when enabled.

Model and user matches share a pink highlight by default. 多来源候选配色 sets separate light and dark colors for each combination. Traditional matches do not change the tint. Delete removes only the matching user entry. The model or traditional dictionary may still suggest the same word.

Euphony 注册现代 Windows 宿主与 COM-less 激活能力，支持 Windows Terminal 的输入法选择。更新后需通过安装包或现有 Install 命令重新注册输入法，并重开 Terminal。

Euphony registers modern-host and COM-less capabilities so it can be selected in Windows Terminal. Updating requires registering the input method again through the installer or the existing Install command, then reopening Terminal.

控制台不读取应用上文，也不累积提交历史，仍可生成无上文候选。短生命周期的 GUI 文本框使用当前会话内的连续提交历史。读取应用上文失败时，输入可继续。

Console hosts use candidates without surrounding text or commit history. Transitory GUI text fields use consecutive commits from the current session. Input continues when optional context cannot be read.

## 常用设置 / Settings

单击托盘图标打开设置；右键菜单提供方案、候选数、排列和常用开关。每个可编辑项提供「恢复默认」按钮，仅重置该项，点击「保存设置」后生效。设置在下一轮输入生效。默认每页 5 个候选，纵向排列，模型候选使用淡绿色背景；可在设置中调整。应用若使用自己的候选界面，其显示样式由应用控制。

Click the tray icon to open settings. Its context menu provides schemes, candidate count, layout, and common switches. Changes apply to the next composition. Defaults are five candidates per page, vertical layout, and a pale green background for model candidates; these can be adjusted in settings. Applications that provide their own candidate UI control its appearance.

“无上下文单字优先词频”选项默认开启：没有上文、只输入一个完整音节时，优先使用单字词频候选；关闭后使用模型生成。候选生成策略见 [开发说明](docs/verification.md#候选生成策略--candidate-generation)。

The “无上下文单字优先词频” option (prefer frequency for a single syllable without context) is enabled by default: when there is no preceding context and only one complete syllable, single-character frequency candidates take priority. Disable it to use model generation instead. See [candidate generation](docs/verification.md#候选生成策略--candidate-generation) for details.

## 上文与用户数据 / Context and user data

Euphony 在本机处理拼音和上文，使用应用提供的光标前文本生成候选。可在设置中关闭读取应用上文；应用不能提供上文时使用会话内连续提交的历史。密码与私密字段不读取上下文、不推理、不学习。

Euphony processes pinyin and context locally, using text before the cursor supplied by the application to generate candidates. You can disable application context in settings. When context is unavailable, it uses consecutive commits within the session. Password and private fields disable context reading, inference, and learning.

「仅精确匹配时优先用户词」默认限制前缀、简拼和未完成音节的加分。只消费部分输入的单字记忆不加分。

The exact-match preference limits the bonus for prefixes, initials and incomplete syllables. A single-character user entry that consumes only part of the input receives no bonus.

用户词默认采用混合召回，也可选择仅规则或仅模型。无法编码的词仍可通过规则召回。关闭「启用用户词」会停止召回和学习，保留已有记录。只关闭「记住词库选择」可继续使用和删除旧词。

User words use hybrid retrieval by default. You can also choose rules only or model only. Rules can recall entries the model cannot encode. Disabling user words stops retrieval and learning while retaining saved entries. Disable only “Remember dictionary selections” to keep using and deleting existing entries without learning new ones.

用户数据保存在 `%LOCALAPPDATA%\Euphony`。第一次创建 `user.sqlite3` 时会导入旧版 `learning.json` 的词条和频次，并保留原文件。之后以数据库为准，即使删空也不会重复导入。切换模型时会按需重新编码，可在设置中查看进度或暂停。正常退出会等待写入完成，异常终止可能丢失尚未写入的操作。

User data lives in `%LOCALAPPDATA%\Euphony`. When creating `user.sqlite3`, Euphony imports entries and counts from the old `learning.json` and keeps the original file. An existing database always takes precedence, even when empty. Switching models can trigger re-encoding. Settings shows progress and lets you pause. Normal shutdown drains writes. A crash can lose pending changes.

`config.json` 保存配置，更新安装资源路径前会备份为 `config.json.before-update`。`webview/` 为页面缓存。模型保存在自行选择的目录。

Preferences live in `config.json`. Updating packaged resource paths preserves `config.json.before-update`. The page cache lives in `webview/`. Models remain in the directory you select.

## Portable 包更新与卸载 / Portable package updates and removal

更新时，将新版本 ZIP 解压到准备保留的目录，再按上方安装步骤运行 `Install` 并注销、重新登录。配置、学习数据和单独下载的模型会保留。

To update, extract the new ZIP into the directory you intend to keep, then follow the installation steps above to run `Install` and sign out and back in. Preferences, learning data, and separately downloaded models are retained.

在普通 PowerShell 中运行 `Status`，检查后台版本、两种 TSF 注册路径及 core / 词库 / KenLM / 模型路径。它不会启动后台；需要时先打开设置或开始输入。若更新后仍显示旧 DLL，注销再登录。

Run `Status` in a normal PowerShell to inspect the broker version, both TSF registration paths, and core / dictionary / KenLM / model paths. It does not start the broker; open settings or type first if needed. If old DLLs remain after an update, sign out and back in.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\manage.ps1 Status
```

卸载时，在同一 Windows 账户的管理员 PowerShell 中运行下列命令。配置、学习数据和模型会保留。注销再登录后可删除旧安装目录；已注册或仍被应用载入的 DLL 不应手动删除。

To uninstall, run the command below in an administrator PowerShell under the same Windows account. Preferences, learning data, and models are retained. Delete the old installation directory after signing out and back in; do not manually delete registered DLLs or DLLs still loaded by applications.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\manage.ps1 Uninstall
```

管理入口还支持 `Start`、`Stop` 和 `Settings`，在普通 PowerShell 窗口中运行。

The manager also supports `Start`, `Stop`, and `Settings`; run these in a normal PowerShell window.

## 开发与贡献 / Development and contributions

源码构建需要 Pixi、Visual Studio C++ 桌面工作负载和 Windows SDK，以及位于 PATH 或由 `VCPKG_ROOT` 指定的 vcpkg。在仓库根目录运行：

Source builds require Pixi, Visual Studio’s C++ Desktop workload and Windows SDK, plus vcpkg on PATH or specified by `VCPKG_ROOT`. Run from the repository root:

```powershell
pixi install --locked
pixi run package
pixi run verify
```

`pixi run build` 会自动准备锁定的 phono-core SDK，也可通过 `PHONO_CORE_SDK_DIR` 指定本地 SDK。`package` 生成 portable 包 `dist/Euphony-<version>-windows-x64.zip`；`verify` 运行自动检查。架构、依赖准备、桌面测试和发布流程见 [开发、验证与发布文档](docs/verification.md)。

`pixi run build` prepares the pinned phono-core SDK automatically. Set `PHONO_CORE_SDK_DIR` to use a local SDK. `package` creates the portable archive `dist/Euphony-<version>-windows-x64.zip`; `verify` runs automated checks. See the [development, validation, and release guide](docs/verification.md) for architecture, dependency setup, desktop tests, and releases.

贡献代码前运行相关检查。依赖来源、词典行为和图标说明见 [THIRD_PARTY.md](THIRD_PARTY.md)、[data/README.md](data/README.md) 和 [img/README.md](img/README.md)。

Run relevant checks before contributing. Dependency provenance, dictionary behavior, and artwork are documented in [THIRD_PARTY.md](THIRD_PARTY.md), [data/README.md](data/README.md), and [img/README.md](img/README.md).

安装 [Inno Setup 6.3+](https://jrsoftware.org/isdl.php) 后运行 `pixi run installer`，可额外生成 `dist/Euphony-<version>-windows-x64-setup.exe`，同时保留便携 ZIP。CI 自动构建、验证并保存两种产物，发布 Release 时上传两者。

With [Inno Setup 6.3+](https://jrsoftware.org/isdl.php) installed, run `pixi run installer` to also create `dist/Euphony-<version>-windows-x64-setup.exe`, retaining the portable ZIP. CI builds, validates, and saves both formats, and attaches both to published Releases.

## 许可证 / License

本项目使用 [Apache License 2.0](LICENSE)，第三方材料保留各自许可证。

This project uses [Apache License 2.0](LICENSE). Third-party material retains their respective licenses.

### 候选窗与回退分词

候选窗的预编辑框默认隐藏，可在设置中开启。颜色模式支持遵循系统（默认）、亮色与暗色；两套配色独立保存，可分别调整背景、模型词、用户词、英文词颜色。选择候选仅绘制细边框，边框颜色与主题背景反色，保留其来源底色。暗色默认使用暗灰背景、暗绿模型词、暗紫用户词和暗黄英文词。

随附词库由 libime 生成传统候选。模型加载期间或模型不可用时仍能继续输入。自定义 TSV / TXT 词库和 ARPA 语言模型使用兼容模式。设置页显示当前使用的引擎。

后台只维护一个 Engine，各输入会话独立保存组合、选词和上下文。修改页大小或布局后，正在输入的组合保留原布局。切换模型、词库或输入方式时保留预编辑文本，重新生成候选，旧列表上的选词操作失效。删除与模型候选重合的用户词后，模型仍可生成相同文本。

中文标点模式支持 `\` / `/` → `、`、`|` → `·`、`$` → `¥`（开启全角功能符号时为 `￥`）、`^` → `……`、`_` → `——`、`{` / `}` → `『』`。常用映射参考 [Rime 标点配置](https://github.com/rime/rime-prelude/blob/master/punctuation.yaml)，保留现有括号配对与数字标点处理。关闭中文标点后仍可直接输入 ASCII 符号。

全角模式可分别配置“全角数字”和“全角功能符号”，默认均关闭。关闭时数字与 `~ @ # ¥ % & * - = + | /` 的输入结果与半角模式一致；开启时相应字符转换为全角。中文标点设置仍独立生效。

## 传统候选库 / Traditional candidate library

[构建与验证说明 / Build and verification](traditional/README.md) · 发行包内路径 / Packaged path `licenses/traditional/traditional/README.md`
