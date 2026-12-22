# CivVIReplay 中文社区开源版（civreplay_ccb）

**CivVIReplay** 是一个用现代 C++ 编写的《文明6》（Civilization VI）多人对战回放可视化工具：读取回放存档、重建每一回合的对局状态，并用 OpenGL + Dear ImGui 实时绘制整张地图与数据面板。

本仓库是基于原版 CivVIReplay 源码整理的**开源社区版本**，面向中文《文明6》社区。为降低上手成本，本版对原版功能做了精简：移除了 Sandbox（沙盒 / 摆拍）与 Tactics（战术绘图）功能，`Navigation` 面板只保留回合切换、播放控制与对局信息，外观参数由随项目发布的默认预设统一提供。原版英文说明见 [README_EN.md](README_EN.md)。

> 适配多人对战常用的平衡与辅助 Mod：**BBG（Better Balanced Game）**、**BBS（Better Balanced Starts）**、**MPH（Multiplayer Helper）**。未使用这些 Mod 的回放存档可能无法完整解析。

---

## 下载

**夸克网盘**：[https://pan.quark.cn/s/a825b39e07bf](https://pan.quark.cn/s/a825b39e07bf)

下载后即可运行 `CivVIReplay.exe`（单文件绿色版，内嵌运行所需资源，无需安装）。

---

## 软件展示

**对局总览面板与回放界面**（`游戏` 面板 · 总览）

![对局总览面板与回放界面](assets/screenshot/screenshot_overview.jpg)

**影院模式：全屏地图与全玩家产出总览**（双队伍视野 · 城市产出铭牌）

![影院模式：全屏地图与全玩家产出总览](assets/screenshot/screenshot_cinema.jpg)

---

## 功能特性

- **回放解析**：解析 `.Civ6Save` 存档，重建玩家、城市、单位、地块改良、科技市政、宗教、伟人、外交等完整对局状态。
- **多存档时间线**：`菜单 -> 打开文件夹` 可一次载入同一局自动存档文件夹，在 `导航` 面板切换回合（影院模式下用方向键逐回合浏览）。
- **地图渲染**：2.5D 地形 / 地貌 / 资源 / 改良 / 区域 / 建筑 / 单位 / 边界 / 河流，支持战争迷雾、视野过滤、宗教 / 大陆 / 宜居吸引力滤镜。
- **中文支持**：城市名中文显示（`CityNamesZh.cpp`），界面、菜单、面板、提示与文件对话框已全部汉化。
- **数据分析面板**：对局总览（总览 / 产出 / 累计 / 时代 / 胜利）、经济统计、金币使用、地图统计、对局进程、科技 / 硬科技、区域、城邦、伟人、政策、宗教、部落村庄、数据包等。
- **多人辅助**：双队伍视野（Dual team vision）、单位滤镜、迷雾。
- **导出**：`.civreplay` 回放文件读写、GIF 导出、默认视图预设（`viewer_preset.ini`）。
- **影院模式（Cinema mode）**：全屏播放地图并叠加 14 种胶片滤镜（原色、暖色电影、冷色夜色、黑白胶片、复古颗粒、黄金时刻、8mm 等）。
  - 快捷键：`← →` 切回合、滚轮缩放、空格复位、`F / 1-9` 切滤镜、`ESC` 退出
  - `Y`：全玩家产出总览（科技 / 文化 / 粮食 / 生产力 / 回合金 / 信仰），按队伍左右分栏、同队同色边框、显示玩家昵称、产出图标按对应颜色着色
  - 鼠标指针替换为古罗马像素箭头，`[` `]` 或 `Option -> Cinema pointer size` 调整大小

---

## 构建

### 环境要求

- Windows 10 / 11（x64），支持 OpenGL 的显卡
- Visual Studio 2022（或更新的 MSVC Build Tools，并勾选“使用 C++ 的桌面开发”）
- CMake ≥ 3.16 并已加入 `PATH`

> 当前仅提供 Windows 构建配置，使用 MSVC 与静态运行库（`/MT`）。

### 构建命令

在仓库根目录执行：

```bat
cmake -S . -B build -A x64
cmake --build build --config Release --target CivVIReplay
```

也可以直接双击 `build.bat`。

构建完成后，可执行文件位于 `build\Release\CivVIReplay.exe`。

本版已把运行所需的 `assets\font`、`assets\image`、`assets\shader` 与默认预设 `viewer_preset.ini` 压缩为资源内嵌进 exe（`build\civreplay_assets.zip`，资源 ID 201），因此 `build\Release\CivVIReplay.exe` 是**单文件绿色版**：下载后直接双击即可运行。首次启动会在 exe 同目录解压出 `font\`、`image\`、`shader\` 与 `viewer_preset.ini`（若 exe 所在目录不可写，如 Program Files，则解压到 `%LOCALAPPDATA%\CivVIReplay`），并写入 `.civreplay_bundle` 标记文件；之后启动会直接跳过解压。构建时仍会把这些资源复制一份到输出目录以兼容旧布局。

---

## 使用

1. 从[夸克网盘](https://pan.quark.cn/s/a825b39e07bf)下载并运行 `CivVIReplay.exe`，或自行构建后运行 `build\Release\CivVIReplay.exe`（单文件，下载后可直接运行）。
2. 首次启动会提示选择：
   - 文明6 游戏安装目录（Steam 库中的 `Sid Meier's Civilization VI`）；
   - BBG Mod 目录。
3. `菜单 -> 打开文件` 打开单个回放存档；`菜单 -> 打开文件夹` 批量载入同一局的多个自动存档。
4. 在 `导航` 面板切换回合、播放 / 停止并查看对局信息（地图外观参数已从面板隐藏，默认使用随项目发布的预设）。
5. 点击 `导航` 面板的“全屏模式”按钮（或 `选项 -> 影院模式`）进入影院模式：按钮会一次性开启全屏、产出总览与双队伍视野；`ESC` 退出。

> 视图预设：仓库根目录的 `viewer_preset.ini` 是随项目发布的默认预设，构建后自动复制到可执行文件同目录并在启动时自动应用。`Navigation` 面板不再提供参数调整与保存入口；如需更换默认外观，可直接编辑这份预设文件（键名与取值范围见 `src/Viewer.cpp` 的 `LoadPreset()`）后重新构建，或直接替换 exe 同目录下的 `viewer_preset.ini`。

> 使用前请确保本机已安装《文明6》及对应 Mod，程序需要读取游戏安装目录下的数据库与素材；界面语言支持中文文本显示，请使用支持中文字体的系统环境。

---

## 目录结构

```text
civreplay_ccb/
├─ CMakeLists.txt        # 主工程构建脚本
├─ build.bat             # 一键配置 + Release 构建
├─ src/                  # 解析、状态模拟与渲染源码
├─ include/              # 头文件、序列化库（cereal）与第三方单头文件
├─ external/             # Dear ImGui、SQLite、ZLib（源码随仓库提供）
├─ lib/                  # GLFW 预编译静态库
├─ assets/
│  ├─ font/              # 界面字体
│  ├─ image/             # 图标、领袖头像、地块与单位美术
│  ├─ shader/            # 着色器与 SPIR-V
│  ├─ resources/         # 程序图标与版本资源
│  └─ screenshot/        # 软件展示截图（README 展示图）
├─ LICENSE               # MIT 许可证
├─ viewer_preset.ini     # 默认视图预设（构建时复制到 exe 目录）
├─ README.md             # 中文说明（本文档）
└─ README_EN.md          # 原版英文说明
```

---

## 第三方依赖与许可

本项目基于 MIT 许可证开源，详见 [LICENSE](LICENSE)（Copyright (c) 2026 Keride）。

仓库内包含或使用了以下第三方组件，均遵循其各自的开源许可：

- Dear ImGui
- GLFW
- zlib
- Cereal
- Lua
- jsoncpp
- SQLite
- stb_image
- ImGuiFileBrowser、gif.h 等

各依赖的版权与许可条款归其原作者所有，请参考对应项目的官方仓库。

---

## 游戏素材与商标声明

《文明6》的游戏图标、领袖头像、地图美术、数据库等素材版权归 **Firaxis Games / 2K** 所有。本仓库中的 `assets/` 相关游戏素材仅用于本地回放可视化展示，**不属于 MIT 许可证的授权范围**。如需公开发布构建产物或再分发仓库，请自行确认素材使用符合 2K 的相关条款。

本项目与 Firaxis Games、2K 及其关联公司无任何关系；“Civilization”“文明”等名称与商标归其权利人所有。

---

## 贡献与反馈

欢迎提交 Issue / Pull Request：

1. 反馈问题时请注明存档的游戏版本、使用的 Mod（如 BBG 版本）及复现步骤。
2. 提交代码前请确认 `cmake --build build --config Release --target CivVIReplay` 可正常构建。
3. 请勿提交游戏存档、`assets/image_backup_*` 等备份目录及构建产物。

---

## 致谢

- **Keride**：原版 CivVIReplay 作者。
- **Vodairo**：`civmodutilities` 库作者，本项目的解析架构与核心回放重建逻辑建立在其工作之上。
- Dear ImGui、GLFW、zlib、Cereal、Lua、jsoncpp、SQLite 等开源项目的维护者与贡献者。
- 中文《文明6》社区的朋友们。
