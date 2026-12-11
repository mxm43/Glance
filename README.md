# Glance 一瞥

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="resources/icons/glance-dark.svg">
  <img src="resources/icons/glance-light.svg" width="72" align="right" alt="Glance logo">
</picture>

一个面向 Windows 的图片 / 视频浏览器，界面与操作习惯对齐 Windows 自带「照片」应用，并在浏览、收藏、排序等方面做了增强。

- 技术栈：**Qt 6 + C++20 + Qt Quick (QML)**
- 分发形式：**免安装绿色版**（可选开启「便携模式」）
- 界面语言：简体中文
- 许可证：**GPL-3.0**（依赖均兼容开源分发，详见[依赖与许可证](#依赖与许可证)）

## 功能

### 与 Windows 照片对齐

| 功能 | 说明 |
| --- | --- |
| 网格浏览 | 自适应网格、单击打开、悬停圆圈选择、缩略图懒加载；缩略图高度恒等于设置里的行高（固定侧边栏等宽度变化时只改变每行数量，卡片不会被放大或缩小） |
| 集成标题栏 | 搜索框位于标题栏，保留系统右键菜单、双击最大化/还原、拖动与边缘缩放；设置位于侧栏底部。详细信息面板或对话框打开时，点击窗口其他任何位置即关闭它，但标题栏的最小化/最大化/关闭按钮始终可用——关闭窗口永远不会被面板或对话框截走 |
| 悬浮侧边栏 | 收起时只留一条 48px 图标栏（收藏夹 / 文件夹 / 设置）；鼠标靠近自动展开并浮在网格之上（不挤压预览区），点右下角图钉可固定；切换固定时缩略图始终保持原始比例——预览区只重排一次并随面板平移，不会横向拉伸，取消固定后保持悬浮直到鼠标离开；`Ctrl+B` 也可切换固定 |
| 浮动工具条 | 网格右上角提供排序、分组；选择后切换为批量收藏、复制、删除/从收藏夹移除、取消选择 |
| 按日期分组 | 网格顶部吸附式日期标签（可开关） |
| 多选 | 点击缩略图右上角圆圈，或 `Ctrl` 点选、`Shift` 连选、`Ctrl+A` 全选；进入多选后按住左键拖动可批量选择，从已选中的图片开始拖动则批量取消（起点那张也会被取消）；拖动时指针靠近网格上/下边缘（边缘带内或拖出网格）会自动滚动，越深入越快，平滑加速、减速，松开鼠标立即停止；滚轮始终可用。全部取消选中后仍保持多选模式，点击空白处、点击预览区域以外的地方，或执行添加到收藏夹/复制/删除等批量操作后才退出 |
| 文件名搜索 | 顶部搜索框实时过滤 |
| 全屏查看 | 滚轮/按键缩放、拖拽平移、双击在「适应窗口 / 100%」之间切换 |
| 图像变换 | 旋转（`Ctrl+R`）、水平翻转 |
| 胶片条 | 查看器底部横向缩略图，浮在画面之上、闲置 3 秒自动隐藏（图片与视频一致），可点击跳转 |
| 信息面板 | 文件名、路径、类型、大小、时间、分辨率与 EXIF 字段 |
| 幻灯片放映 | `F5` 进入，间隔可配置（1–15 秒） |
| 删除到回收站 | `Delete`，使用 Windows 回收站，可恢复 |
| 视频播放 | 打开及调整进度后自动播放，支持暂停、音量（0–200%，超过 100% 使用软件增益放大）、静音、循环；控件闲置 3 秒后隐藏，鼠标移动时显示，半透明叠加且不改变视频画面尺寸 |
| Windows 集成 | 设为桌面背景、复制、打印、用其他应用打开、在资源管理器中显示、属性 |
| 拖放 | 把文件或文件夹拖进窗口即可浏览 |

### 增强功能

- **多目录浏览**：侧边栏可添加任意多个文件夹，「所有文件夹」视图同时展示全部根目录内容；文件夹支持**拖动排序**（顺序会被记住）；鼠标悬停文件夹行会提示完整路径。
- **递归浏览**：可开启「包含子文件夹」，对当前目录或全部根目录生效。
- **多收藏夹**：可创建任意多个收藏夹；条目既可以是单个图片/视频，也可以是**整个文件夹**。收藏的文件夹会展开成它里面的图片与视频，侧边栏可展开收藏夹查看、移出已收藏的文件夹；右键这些文件夹可以直接打开、在资源管理器中定位或移出收藏夹。
- **收藏夹内的浏览体验与网格一致**：搜索框、排序（文件名/时间/大小/类型/尺寸，升降序）、按日期分组与时间轴都对整个收藏夹生效，而不是分文件夹各自排序。
- **文件级收藏状态**：文件夹里的单个文件可以单独收藏或取消；单独收藏的文件在文件夹移出收藏夹后仍然保留，单独取消的状态只跟随该文件夹存在。
- **收藏夹导出 / 导入**：`.jsonl` 流式格式，条目很多时内存占用恒定（详见[收藏夹文件格式](#收藏夹文件格式)）。
- **多维度排序**：文件名（自然排序）、创建时间、修改时间、文件大小、类型、图像尺寸，均支持升降序。
- **文件关联**：一键把常见图片/视频扩展名注册到当前用户（`HKCU\Software\Classes`，无需管理员权限），再在系统「默认应用」中确认即可双击打开。绿色版目录被移动、或从旧版 `PicViewer.exe` 升级后，启动时会自动把已注册的关联指向当前的 `Glance.exe`。
- **便携模式**：程序目录放一个空的 `portable.txt`，配置、收藏夹数据库与缩略图缓存都会保存在程序目录下。
- **命令行打开**：`Glance.exe <文件|目录>`（文件关联即通过此入口工作）。
- **单实例交接**：默认「用已有窗口打开」，第二次启动会把文件/目录转交给正在运行的窗口后自动退出（同一时刻只有一个进程占用配置与缓存）；在设置中可改为「新窗口打开」。
- **临时文件夹区域**：若设置里关掉「打开文件时把文件夹加入文件夹列表」，通过文件关联打开的文件夹会进侧边栏的「临时文件夹」，不写入配置；右键可「保存到文件夹列表」或移出，已保存的文件夹不会重复进入。

## 支持的格式

| 类别 | 格式 |
| --- | --- |
| 图片 | JPG/JPEG/JFIF、PNG、APNG、GIF、BMP、WebP、TIFF、ICO、CUR、SVG、TGA、WBMP、PBM/PGM/PPM、XBM/XPM、DDS、AVIF、JXL |
| 相机 RAW | CR2、CR3、NEF、NRW、ARW、SR2、DNG、ORF、RW2、RAF、PEF、SRW、X3F 等 |
| HEIF | HEIC、HEIF、HIF |
| 视频 | MP4/M4V、MOV、MKV、WebM、AVI、WMV/ASF、FLV、MPG/MPEG、M2TS/MTS/TS、3GP/3G2、OGV、VOB |

- HEIC/HEIF 与多数 RAW 依赖 Windows 系统解码器（与系统「照片」应用一致）：HEIC 需要安装免费的「HEIF 图像扩展」（部分设备还需「HEVC 视频扩展」），RAW 需要厂商或系统 RAW 扩展。安装后 Glance 会通过 Windows Imaging Component (WIC) 自动解码。
- 视频解码使用 Qt 6 Multimedia 自带的 **FFmpeg 后端**（LGPL），Qt 官方二进制已内置，无需额外安装。
- 动图（GIF / 动画 WebP / APNG）在查看器中自动播放。

## 快捷键

| 按键 | 功能 |
| --- | --- |
| `←` / `→`、`PageUp` / `PageDown` | 上一个 / 下一个文件（图片、视频统一） |
| `Alt+←` / `Alt+→` | 视频后退 / 前进 5 秒，并自动继续播放 |
| `Home` / `End` | 第一张 / 最后一张（网格内） |
| `Enter` | 在查看器中打开当前项 |
| `Esc` | 关闭查看器 / 退出幻灯片 |
| `空格` | 下一张；视频为播放 / 暂停 |
| `鼠标滚轮`、`+` / `-` | 缩放 |
| `0` | 适应窗口 |
| `1` | 100% 原始大小 |
| 双击 | 适应窗口 / 100% 切换 |
| `Ctrl+R` | 旋转 90° |
| `Delete` | 移到回收站 |
| `F5` | 幻灯片放映 |
| `F11` | 全屏窗口 |
| `Alt+F4` | 关闭 Glance |
| `Alt+空格` | 打开窗口系统菜单 |
| `Shift+F10` | 打开当前项的右键菜单 |
| `M` | 视频静音 |
| `Ctrl+O` | 添加文件夹 |
| `Ctrl+Shift+O` | 新建收藏夹 |
| `Ctrl+B` | 固定 / 取消固定侧边栏 |
| `Ctrl+,` | 设置 |

## 构建

### 环境要求

- Windows 10 1809+ / Windows 11
- Visual Studio 2022（含 MSVC v143 生成工具）
- CMake 3.21+ 与 Ninja
- Qt 6.5+（开发使用 6.8.3，组件：`qtbase`、`qtdeclarative`、`qtmultimedia`、`qtimageformats`、`qtsvg`、`qtshadertools`、`qt5compat`、`qttools`）

### 命令行构建

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_PREFIX_PATH="D:/Qt/6.8.3/msvc2022_64"
cmake --build build
```

### 运行

```bat
build\Glance.exe "D:\Pictures"
```

调试构建需要 Qt 运行时；可直接把 `D:\Qt\6.8.3\msvc2022_64\bin` 加入 `PATH`，或执行 `packaging\deploy.ps1` 生成带运行库的绿色版目录。

### 测试

```bat
build\favorites-tests.exe
:: 或
ctest --test-dir build -R "favorites|ui-interactions" --output-on-failure
```

测试覆盖收藏夹大数据量导出/导入（2 万条目）、收藏夹多选与批量移除、缩略图单击打开与圆圈选择、标题栏双击最大化/还原、视频自动播放/跳转/切换及控件自动隐藏时的画面尺寸、音量 200% 的软件增益（含削波与回退）。UI 测试会生成临时 AVI 视频与静音 WAV，无需下载媒体或安装编码器；需要可用的 Windows 图形会话。

UI 测试明细保存在构建目录的 `ui-test-results.txt` 中。

## 打包

```powershell
.\packaging\deploy.cmd
```

`deploy.cmd` 是 `deploy.ps1` 的包装脚本，会以 `-ExecutionPolicy Bypass` 启动 PowerShell（仅对本次进程生效，不修改系统策略），因此在默认禁止运行脚本的机器上也能直接使用。

脚本会自动从构建目录的 `CMakeCache.txt` 定位 Qt，并优先使用 `build-release`（其次 `build`）。也可以显式指定参数：

```powershell
.\packaging\deploy.cmd -BuildDir .\build-release -OutDir D:\Apps\Glance -QtBin "D:\Qt\6.8.3\msvc2022_64\bin"
```

脚本会调用 `windeployqt` 复制 Qt 运行库与 QML 模块，并写入 `portable.txt`（便携模式）。把 `dist\Glance` 整个目录拷走即可运行，无需安装。

> 若直接运行 `.ps1` 提示「禁止运行脚本」，改用 `deploy.cmd`，或执行：
> `powershell -NoProfile -ExecutionPolicy Bypass -File .\packaging\deploy.ps1`

## 收藏夹文件格式

导出的 `.jsonl`（JSON Lines）文件每行一个 JSON 对象，天然流式，条目规模大时内存占用恒定：

```jsonl
{"format":"picviewer-favorites","version":2,"collection":"旅行照片","exported":"2026-12-11T08:00:00Z"}
{"kind":"file","path":"C:/Photos/IMG_0001.jpg"}
{"kind":"folder","path":"C:/Photos/2026 春节"}
{"kind":"file","path":"C:/Photos/2026 春节/IMG_0101.jpg","state":"excluded"}
```

- `state":"excluded"` 表示该文件被单独取消收藏（仅对收藏文件夹里的文件有效），导入后原样还原。
- 导入时若同名收藏夹已存在，会自动创建 `名称 (2)`，不会覆盖已有数据。
- 导入也兼容整体 JSON 文档（顶层数组或 `{"items":[...]}` 对象），便于脚本生成。
- 日常浏览只查询 SQLite（含索引），导出/导入按需触发，两者互不影响。

## 项目结构

```
src/
  core/            平台无关核心：扫描、模型、排序、缩略图、收藏夹、设置
  main.cpp         应用入口（命令行参数、便携模式、样式）
qml/
  Main.qml         主窗口：命令栏、侧边栏、网格、对话框
  components/      网格单元格、查看器、胶片条、信息面板等组件
tests/             收藏夹导出/导入测试
packaging/         绿色版打包脚本
```

- `core` 不依赖 QML，Windows 专用能力（回收站、壁纸、文件关联、WIC 解码）封装在独立文件中，便于后续移植到 macOS/Linux。
- 缩略图在独立线程池中生成并缓存到磁盘，网格只从缓存读取小图，大目录下依然流畅。

## 依赖与许可证

| 组件 | 用途 | 许可证 |
| --- | --- | --- |
| Qt 6（Core/Gui/Quick/QuickControls2/Multimedia/Svg/Sql/Widgets/PrintSupport） | UI、图像、视频、数据库 | LGPL-3.0（动态链接） |
| FFmpeg（Qt Multimedia 后端，随 Qt 官方二进制分发） | 视频解码 | LGPL-2.1+ |
| SQLite（Qt SQL 驱动） | 收藏夹数据库 | Public Domain |
| Windows Imaging Component / Media Foundation | HEIC、RAW、视频缩略图（系统组件） | 系统组件 |

本项目以 GPL-3.0 发布，见 [LICENSE](LICENSE)。发布二进制时请保留 Qt/FFmpeg 的 LGPL 声明，并保持 Qt 库动态链接。

## 已知限制 / 后续计划

- 人脸识别、OneDrive 同步、相机/手机导入等依赖云端或 AI 的能力不在当前范围内。
- 视频缩略图与 HEIC/RAW 解码依赖系统编解码器；缺失时网格显示占位图。
- 计划中：图片基础编辑（裁剪、亮度/对比度、滤镜）、视频裁剪与帧提取、更完善的全屏自动隐藏控件。
