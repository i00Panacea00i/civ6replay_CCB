# CivVIReplay 使用教程：载入本地《文明6》存档

本教程以多人对战自动存档为例，演示如何把本地《文明6》存档导入 CivVIReplay 并开始回放。全程只需 5 步。

> 开始前请确认已从[夸克网盘](https://pan.quark.cn/s/a825b39e07bf)下载并解压/放置好 `CivVIReplay.exe`，且本机已安装《文明6》。首次启动时需按提示选择《文明6》安装目录与 BBG Mod 目录；单文件版首次启动会先解压运行资源，请稍等几秒。

---

## 第 1 步：搜索本地《文明6》存档

在 Windows 任务栏搜索框输入 `Sid Meier's Civilization VI`，在搜索结果中找到带“文件夹 · 在 My Games 中”字样的 **Sid Meier's Civilization VI** 文件夹并打开。

![搜索本地文明6存档文件夹](assets/screenshot/tutorial/1_search.png)

也可以直接打开资源管理器，依次进入：

```text
文档\My Games\Sid Meier's Civilization VI\Saves\
```

- 多人对战自动存档位于 `Saves\Multi\`
- 单人存档位于 `Saves\Single\`

---

## 第 2 步：复制存档文件

进入存档目录后，可以看到 `AutoSave_0001.Civ6Save`、`AutoSave_0002.Civ6Save` 等文件。按 `Ctrl + A` 全选（或按住 `Ctrl` 逐个点选需要的回合），右键选择 **复制**（或按 `Ctrl + C`）。

![全选并复制存档文件](assets/screenshot/tutorial/2_copy.png)

> 同一局的自动存档建议全部复制到同一个文件夹，这样 CivVIReplay 才能按回合顺序完整回放整局时间线。

---

## 第 3 步：粘贴到纯英文名称的文件夹

新建一个用于存放回放的文件夹，**文件夹名字必须为英文**（例如图中的 `saves_1`，放在“下载”目录下），进入该文件夹后右键选择 **粘贴**（或按 `Ctrl + V`）。

![粘贴存档到英文文件夹](assets/screenshot/tutorial/3_paste.png)

> **重要：** 软件的文件浏览器只能识别英文文件夹名，中文名称的文件夹可能无法打开或读取不到存档。请确保存放存档的文件夹（以及尽量让上级路径）使用英文或数字命名，例如 `D:\civ6\saves_1`。

---

## 第 4 步：在 CivReplay 内选择文件夹

启动 `CivVIReplay.exe`，点击顶部菜单 **菜单 → 打开文件夹**，弹出“打开文件夹”窗口。

在窗口左侧/列表中进入刚才存放存档的目录（图中为 `Downloads`），在右侧列表中选中 `saves_1` 文件夹（下方“打开:”输入框会显示 `saves_1`）。

![在 CivReplay 中选择存档文件夹](assets/screenshot/tutorial/4_select.png)

---

## 第 5 步：点击“选择”读取存档

点击窗口右下角的 **选择** 按钮，软件会自动读取该文件夹内的全部 `.Civ6Save` 存档。左下角“导航”面板会显示加载进度（如图中的“加载中 14/20”），加载完成后即可看到对局总览与地图。

![存档载入完成后的对局界面](assets/screenshot/tutorial/5_loaded.jpg)

读档完成后可以：

- 在 **导航** 面板切换回合、播放 / 停止、调整播放速度；
- 点击 **全屏模式** 进入影院模式（全屏地图 + 产出总览 + 双队伍视野，`ESC` 退出）；
- 在 **游戏** 面板查看总览、产出、累计、时代、胜利等数据；
- 通过顶部 **菜单 → 打开文件** 单独打开某一个 `.Civ6Save` 存档。

---

## 常见问题

**1. 打开文件夹后列表里看不到存档 / 文件夹打不开**
检查存放存档的文件夹名是否为纯英文；确认文件后缀为 `.Civ6Save`；也可以先用 **菜单 → 打开文件** 直接选择单个存档验证能否读取。

**2. 读档后地图或数据不完整**
本软件适配多人对战常用的 **BBG（Better Balanced Game）**、**BBS（Better Balanced Starts）**、**MPH（Multiplayer Helper）** 等 Mod，未使用这些 Mod 或版本不匹配的存档可能无法完整解析。

**3. 首次启动或刚打开时界面空白/黑屏**
单文件版首次运行需要先解压约 46 MB 的资源，稍等片刻即可；若长时间无响应，请检查解压目录是否有写入权限（exe 所在目录不可写时会自动解压到 `%LOCALAPPDATA%\CivVIReplay`）。

**4. 软件提示选择路径**
首次启动会要求选择《文明6》游戏安装目录和 BBG Mod 目录，按弹窗指引选择对应文件夹即可（Steam 库中 `SteamApps\common\Sid Meier's Civilization VI` 与 `SteamApps\workshop\content\289070` 下的 BBG 目录）。
