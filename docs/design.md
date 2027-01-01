# SceneAnchor 设计规格

日期：2026-08-17
状态：已实现并在 **Windows 真机**的 OBS 33.0.1 上跑过发布清单的第 1–8、10–13、15–20 项；第 9 项（副画布）不适用，第 14 项已于 2026-10-31 在 33.0.0 全新配置上通过，第 15 项的真实自定义色对话框点选也已通过，第 18 项用带扫描码的注入按键重跑过并修掉一个热键拿不到键盘焦点的缺陷（浮动 dock 的顶层窗口没被激活），发版前又用真键盘上的物理按键按过一次，通过；第 21 项（安装与升级清理）已于 2026-10-31 在 ProgramData 与便携版两种布局上通过。macOS 与 Linux 只有 CI 构建，从未真机运行过，见 §8
最后更新：2026-11-01
仓库名与模块名：`scene-anchor`。**刻意不加 `obs-` 前缀**——obs-plugintemplate wiki 明确不建议
模仿 obs-studio 内部模块的命名（`obs-x264`、`obs-filters` 一类），理由是用户难以分辨哪些是
第三方插件、哪些是 OBS 自带功能。名称同样不含 tree；tree/folder 等发现性关键词放仓库描述、
GitHub topics 与论坛资源页标题，不进名字。

> **代码以 `src/` 为准，设计意图以本文件为准。** 开发期的 12 任务实施计划不再随仓库分发：
> 它含有此后被推翻的旧实现（例如颜色标签早期的 `setData(c, Qt::BackgroundRole)` 整行着色），
> 留着只会被当成现状读。

## 1. 定位

OBS 场景文件夹树 dock。与 DigitOtter/obs_scene_tree_view、TheThirdRail/scene-tree-view 同类，三个差异点，全部有据可查：

1. **文件夹不会丢**：树存进场景集合 JSON 的 `modules` 节点，与场景同文件。复制/切换/重命名/导出集合、插件卸载，数据都跟着走。现有插件把树存在自己的 `scene_tree.json`（以集合名+场景名为 key），直接导致其 issue #37/#42/#43（复制/切换集合丢文件夹）；TheThirdRail 的 #5 是同一件事（导出/导入/复制集合丢布局）。2026-11-01 一手复核：四条 issue 均仍在跟踪器里。
2. **不会无声地死**：只用公开 API。公开 API 弃用有多版本重叠期和编译警告；现有插件调私有槽（`SLOT(DuplicateSelectedScene())` 等），OBS 30/31/32 各死一次，且 `ScenesReordered` 已静默失效。
3. **整理+查找+切换做全**：OBS 官方 RFP #5076（$2500，2021 年至今未落地）的社区提案收敛于"文件夹+颜色标签+搜索过滤"三件套，现有插件只做了文件夹。

## 2. 范围（一次性全部实现，不分期）

**包含**：文件夹树（无限嵌套）、多选拖拽、搜索实时过滤、颜色标签（8 预设 + 自定义，按背景自适应对比度）、MRU 最近场景条（数量随宽度自适应）、完整右键菜单、双击行为可配、点击/方向键是否切换/MRU 显隐/图标显隐三个开关、树操作 undo/redo、场景删除 undo、三平台 CI。

**不做**（决定过，非延期）：
- **副画布场景一概不进树**（2026-08-18 决定，推翻了早先「显示但不可切换」的做法）。OBS 33 仍然没有「设置某画布当前场景」的 API，frontend 层只有 `get_canvases`/`add_canvas`/`remove_canvas`。看似通用的 `obs_canvas_set_channel(cv, 0, scene)` 不可用：OBS 前端自身从不调它（libobs 唯一调用点是 `obs_set_output_source` 内部、仅对主画布），且建画布的插件通常在 channel 0 上挂**转场源而非场景**（Aitum Vertical 的 `CanvasDock::SwitchScene`），写进去等于顶掉转场槽位、画面硬切、令对方记录的当前场景与实际画面失同步——「通用支持」实为主动破坏。个别厂商确有自己的口子（Aitum ≥1.6.1 的 `aitum_vertical_switch_scene` 全局 proc），但逐厂适配做一不做二既不公平也难维护。判据是这个 dock 的三个动词：找到、整理、切换；切不了的场景只占两个，不足以换一个 UI 分区。副画布场景在它自己的 dock 里切换，那里也是它们该在的地方。README 声明。
- 同步真实顺序回原生 Scenes dock——无公开 API，做了就回到私有依赖老路。
- 从旧插件迁移导入、文件夹级热键、场景缩略图、树导出——未选入。

**已知限制**（README 必须声明）：删除一个**被其他场景嵌套引用**的场景后，撤销会恢复该场景本身及其子源，但**不会恢复它在父场景中的摆放条目**。OBS 自身的删除路径为此额外做了 `scene_used_in_other_scenes` 检测与 `RemoveSceneAndReleaseNested` 处理（`frontend/widgets/OBSBasic_Scenes.cpp:316-364`），本插件未实现该机制。取舍理由：嵌套场景属进阶用法，而补齐它需要枚举全部场景、快照父场景并在撤销时重建其条目，复杂度显著；宁可发布一个写明的缺口，也不发布一个未说明的。

**已知限制**：无。副画布场景不再进树，早先那条「副画布场景被外部改名后显示滞后」随之消失——它的根源是 libobs 只为主画布转发 `source_rename`（`obs-canvas.c:371-395`），而现在树里本来就只有主画布场景。

集合切换时，`ObsBridge` 在 CHANGING、CLEANUP 或加载回调第一次到达时更新集合序号。旧集合仍可保存，面板取消未执行的点击、编辑、菜单和同步任务。新集合就绪后重新绑定回调并重建行，即使复制集合复用了场景 UUID，也不会沿用旧行。拖拽数据附带集合序号，仅在同一集合内有效。

`tree_model.cpp` 处理拖放，`tree_view.h` 负责自绘，`scene_menu.cpp` 构建右键菜单，`mru_bar.cpp` 管理最近使用条。OBS 前端约定的设置键集中在 `obs_compat.cpp` 中，无法获取设置时跳过相关菜单。

**已知灰区**（README 声明）：转场覆盖用 `obs_source_get_private_settings` 的 `"transition"`/`"transition_duration"` key，多画面显隐用 `"show_in_multiview"`——API 公开但 key 是前端约定。多画面投影开着时切显隐不能即时刷新（无公开刷新入口），下次重建生效。

## 3. 架构（6 个翻译单元，约 3200 行含头文件）

| 文件 | 职责 |
|---|---|
| `tree_store.{h,cpp}` | 树结构唯一真相。纯数据+操作，不碰 Qt UI。节点：`folder{name,color,expanded,children}` / `scene{uuid,name,color}`（name 为复制集合后的回退解析器，见 §4）。序列化只讲 JSON 字符串（`toJson`/`fromJson`，同时是 undo 载荷）。**整个文件不 include 任何 libobs 头**——`obs_data` 的边界在 `obs_bridge` 里，存盘时才把这个字符串塞进集合的 modules 节点。单元测试因此只链 `Qt6::Core` 就能跑，不需要 OBS |
| `tree_dock.{h,cpp}` | QWidget dock（`obs_frontend_add_dock_by_id`）。搜索框 + MRU 条 + QTreeView + 工具栏。从 TreeStore 全量重建投影到 QStandardItemModel |
| `obs_bridge.{h,cpp}` | 所有 libobs/frontend 调用集中于此：事件回调、save/load 回调、场景操作、undo 注册 |
| `projection.{h,cpp}` | TreeStore 的树 → 扁平行序列（`RowPlan`）。抽出来是为了让「哪些行、什么层级、什么顺序」能脱离 Qt 单独测；dock 只负责把行画出来 |
| `contrast.{h,cpp}` | WCAG 相对亮度、对比度与「把色调到对一组背景都达标」的求解。同 `projection` 的理由：能脱离 libobs 与 Widgets 单测（只需 Core+Gui 的 QColor） |
| `module.cpp` | `obs_module_load/unload` + 全局单例 |

依赖：libobs、obs-frontend-api、Qt6::Widgets。无第三方库。

## 4. 数据模型

存储：场景集合 JSON → `modules` → `"scene_anchor"`，值为**不透明 JSON 字符串**（非嵌套对象）。

**为什么是字符串而非对象**：`obs_data` 的数组只能装对象 —— `libobs/obs-data.c:464-484` 的 `obs_data_add_json_array` 对非对象元素直接 `continue` 丢弃。若让 obs_data 解析我们的 JSON，`"mru": ["uuid1","uuid2"]` 这类标量数组会被**静默清空**（已在真实 OBS 生命周期中实测复现：`[1,2,{"deep":true}]` 存回后变成 `[{"deep":true}]`）。存成字符串则 obs_data 不参与翻译，任何格式零损失，且 §4 的 foreign 护栏「原始串一字不动」由此真正成立。

```jsonc
{ "version": 1,
  "canvases": { "<canvas-uuid>": { "tree": [
      { "t": "folder", "name": "开场", "expanded": true, "color": "#d13438", "children": [
        { "t": "scene", "uuid": "a1b2...", "name": "待机" }        // name = uuid 失效时的回退解析器
      ]}
  ] } },
  "mru": ["uuid1", "uuid2"] }
```

**所有权规则**：
- store 只记录用户主动放置过的条目。未放置的场景 → 重建时按 OBS 原始顺序追加在树底部「未归类」尾区（纯视图层，不写入 store）。拖进文件夹的那一刻才进 store。这一段现在有一条不可选、不可编辑、但能作为放置目标的表头行（`RowPlan::Header`，文案 `SceneAnchor.UnfiledHeader`）标出「哪些还没整理」——此前它与文件夹外的场景行同缩进同图标，唯一的区别是位置，用户扫不出来。
- 场景引用**以 UUID 为主键、场景名为回退解析器**（`uuid` + `name` 两个字段都存）。改名因此是零成本事件（uuid 存活，永不走回退）。

  **为什么必须有回退**：OBS 33.0.0 复制场景集合时（`SetupDuplicateSceneCollection`，`frontend/widgets/OBSBasic_SceneCollections.cpp`）会对 `sources` 数组逐项执行 `obs_data_set_string(data, "uuid", os_generate_uuid())` —— **每个场景都换新 uuid**。而 `modules` blob 随文件整份拷贝、内容不被触碰。若只认 uuid，复制后整棵树的场景全部变僵尸被清除，本文档 §1 差异点 1 的旗舰主张即为假。
  对照：`SetupRenameSceneCollection`（:207-240）只改文件名与 name 字段，uuid 保留；canvases 存于独立的 `"canvases"` 数组（:869/:1175），复制时不重生 —— 故 canvas 键无需回退。

  **为什么名字是可靠回退而非启发式**：OBS 强制 source 名全局唯一，且复制集合时名字逐字保留，映射是精确的。名字仅在 uuid 未命中时使用，不会重新引入竞品那类"改名断链"（竞品败因是以名字为主键、且存在以集合名索引的侧文件里）。

  **解析顺序（必须先解析后清除）**：加载时对每个场景节点，uuid 命中活跃集则直接用；未命中但名字命中则**就地改写为新 uuid（自愈）**；两者都未命中才判为僵尸清除。
- 文件夹按位置存，无唯一名要求（旧插件的全套名字查重机器不存在）。
- **僵尸条目只在 load 时清理，会话内永不清理**：场景被删 → 视图跳过，store 保留 → Ctrl+Z 恢复同 UUID 场景回到原文件夹。
- **版本护栏**：存储 `version` 高于支持版本 → 树按平铺显示，save 时把原始 blob 原样写回不覆盖（防降级毁数据，~15 行）。

**设置分层**：用户偏好 → `obs_frontend_get_user_config()` 的 `[SceneAnchor]` 段；树/颜色/展开态/MRU 列表 → 集合 modules 数据。

目前的偏好项（键名与默认值成对定义在 `tree_dock.h` 的 `Opt` 常量里，读取处与菜单勾选处取同一份，避免两边各写一遍默认值而分叉）：

| 键 | 默认 | 含义 |
|---|---|---|
| `DoubleClick` | `transition` | 双击行为：`transition` / `rename` / `none` |
| `SelectSwitches` | `true` | 点击松手、方向键选中是否切换场景；右键和拖动整理不切换 |
| `ShowMru` | `true` | 是否显示最近使用条 |
| `SceneIcons` | `true` | 是否显示行图标，**文件夹与场景一起管**（键名是第一版留下的，改名会丢用户已落盘的设置）|

**注意**：OBS 退出时会把这些值落盘，因此**改代码里的默认值对已运行过本插件的用户无效**——默认值只对全新安装生效。

## 5. 重建算法（核心循环）

任何变动（OBS 事件 / 用户操作 / undo）→ 全量重建视图：

1. `obs_get_main_canvas()` 取主画布 uuid；`obs_frontend_get_scenes` 取场景，按 `obs_source_get_canvas` 过滤掉副画布（未挂画布视同主画布），得 (uuid, name) 活跃集
2. 走 store 树：folder → 建节点；scene-uuid ∈ 活跃集 → 建节点（名字取实时值）标记已消费；∉ → 跳过（store 保留）
3. 活跃集未消费残余 → 未归类尾区（有残余时先插一条 `Header` 表头行）
4. 恢复展开态（store，逐文件夹设开/关，不先整树 collapse）、选中（按 UUID）、滚动位置；高亮当前场景

O(n)，n 为场景数（基准按 600 跑）。单 canvas 时不显示 canvas 分组层。自发操作用布尔重入锁挡事件重建（如建场景：create → 拿 uuid → store 插入 → 重建）。

实时路径不重跑整棵树：rebuild 时建 uuid→item 索引，program/preview 切换只改旧/新两行的字体；MRU 条只对最近 ≤5 个 uuid 调 `obs_get_source_by_uuid` 取名（并校验主画布），不再为它枚举全部场景或重建全部 chip。基准与归因开关见 §9。

## 6. 交互

| 交互 | 实现 |
|---|---|
| 双击 | 可配：转场（默认）/ 重命名 / 无。Studio 模式单击设预览。双击行为为「无」时没有第二击要保护，单击立即切换；另两种模式仍等过一个系统双击间隔 |
| 搜索 | `QSortFilterProxyModel` + `setRecursiveFilteringEnabled(true)`；非空全展开，清空恢复 store 展开态。树下面有一行状态：搜不到东西时说「没有匹配 · 按 Esc 清空」（此前是一片空白，看起来像插件坏了），有结果时说「搜索中不能拖动或新建」（禁拖、禁新建都是有意的，见下条，但界面上以前完全没交代）。判断有无结果走 `indexBelow` 的**可见顺序**，文件夹行也算结果；无文件夹时的空状态提示在过滤期间隐藏（它会指向已被禁用的新建按钮），清空后回来。 |
| MRU | 监听 `SCENE_CHANGED` 头插去重，上限 5，树上方 chips，点击即切，不参与拖拽。**画几枚、每枚多宽由 dock 宽度算出**：先试「每一枚都放得下全名」的最大数量，试不出才退到「省略后至少还剩 48px」；再都不行就画一枚，剩下的进末尾的「⋯」菜单——挤掉的东西必须在界面上有出口，不能只留在日志那句 `dropped for width` 里。省略取 ElideMiddle：OBS 场景名普遍带类别前缀，从尾部截会让多个 chip 长得一模一样。**条高不随宽度变**：取不受宽度约束时的 chip 高度——被压窄的按钮 `sizeHint` 会变高，拿它定条高会让整棵树随 dock 宽度上下爬（量具实测 36 vs 24）。名字按 uuid 现查（最多 5 个），不依赖全场景枚举 |
| 多选拖拽 | `ExtendedSelection`；drop 按序插入（修复旧插件 row 不递增 bug） |
| 颜色 | 8 个预设 + 自定义（QColorDialog）+ 清除，folder/scene 通用。**呈现方式：给该行已有的图标染色**，不新增视觉元素；绘制前按**这一行的色真会落在的两块背景**（树底 `Base` 与选中高亮条 `Highlight`）把明度调到 WCAG 图形门槛 3:1（色相饱和度不动），故存的是用户原色、画的是可读版本。关掉图标后同一支色当**文字**用，按正文门槛 4.5:1 再解一次。菜单里当前色以描边环标示——带图标的 QAction 其勾选标记会被图标盖掉 |
| 删除场景 | 确认对话框 → `obs_source_remove`，注册 undo |
| 新建文件夹 | 插入后立即选中并进入行内改名（与新建场景先要名字同一节奏）；连续创建不会再得到一排同名「新文件夹」 |
| 图标 | 自带 SVG（folder/scene/plus/minus 各深浅两套）。**深浅判定不用 `obs_frontend_is_theme_dark()`**：它返回的是解析自主题文件 `dark:` 键的 `OBSTheme::isDark`，System 主题没有该键、成员未初始化，返回值不可信。改问树视图实际画在什么背景上：`view_->palette().color(QPalette::Base).lightness() < 128` |

**右键菜单**（全公开 API）：转场到此场景 / 重命名（右侧标 `F2`，只显字不注册 QAction 快捷键——注册会抢 OBS 的全局键）/ 创建副本 / 删除场景（后果与可逆性写在 tooltip）/ **滤镜 ▸**（复制、粘贴、打开滤镜窗口；粘贴灰着时 tooltip 说明要先复制）/ **投影 ▸**（窗口投影、全屏投影 → `QGuiApplication::screens` 枚举显示器，报**物理**分辨率并按 `devicePixelRatio` 换算，Qt 6.11 仍没有 `QScreen::physicalGeometry()`）/ 截屏（`obs_frontend_take_source_screenshot`）/ 转场覆盖（子菜单含「时长」标签 + SpinBox）/ 多画面显隐 / 颜色子菜单。文件夹项：新建子文件夹 / **在此文件夹新建场景**（与底部 ＋ 按钮同一条 `createSceneInFolder`）/ 重命名 / 颜色 / 解散（子项上移）/ 删除（含场景则确认）。滤镜与投影各自收一层，是因为这层菜单此前有 18 行、比 dock 本身还高，一屏放不下。

**Undo/Redo**（`obs_frontend_add_undo_redo_action`）：
- 树操作（移动/建删改文件夹/颜色）：undo_data = 操作前树 JSON 串，回调反序列化+重建，单一路径无特例
- 场景删除：`obs_save_source` 快照场景 + 树 JSON；undo 时 `obs_load_source` 恢复场景并还原树

## 6b. UI 取舍记录（真机实测后补，2026-08-18）

写下来是因为这几条都试错过不止一轮，且失败原因不看现象无法预判。

**颜色标签的呈现，换过三版**
1. `Qt::BackgroundRole` 铺满整行 —— 与 Qt 的选中高亮抢同一个视觉通道，带色行看起来像被选中。
2. 行左侧独立色带 —— 近了与图标粘成一坨、远了飘成孤立一列，中间没有好位置；且为腾出槽位需要两遍绘制。期间误以为 `QTreeView::item { padding-left }` 能让位，**装了自定义 delegate 之后该样式表规则完全不生效**，据此算出的坐标把色带画到了展开箭头上。
3. **给行内已有的图标染色**。不新增元素，因而没有远近问题；饱和色图标夹在一列灰图标里扫视效率更高。`ColorBarDelegate` 及其全部坐标常量随之删除（净减 46 行）。

**为什么不改成一组"深浅通吃"的固定预设色**：解存在但窗口极窄。真机实测树背景 #272A33、浅色主题 #E5E5E5，同时满足 3:1 的亮度区间只有 L∈[0.17,0.23]，八个色相被压到同一亮度且必须满饱和，解出来是 #f80000 / #927900 / #da00da 之流。且标签色是用户数据，按主题换值会让同一集合在不同主题下显示成不同颜色。改为绘制期按实际背景调明度，一份存储值两种主题都成立。

**同一支色要同时对两块背景达标**（2026-10-03 量具实测）：图标是重建时烘进 pixmap 的，画下去之后这一行选不选中它不知道，所以求解时必须同时满足**树底**与**选中高亮条**。此前只按树底解，暗色主题实测红 #d13438 对树底 2.98:1、对高亮条 #284CB8 只有 **1.55:1** —— 选中那一刻标签等于没带色。现在 `readableOn()` 一次对一组背景取最苛刻的解，解出红 #e78f91（两块分别 5.96 / 3.10）。不为此把 delegate 请回来（§6b 上面记着 delegate 为什么被删）。

**关掉图标时，选中那一行看不到标签色**：无图标模式下色走 `QPalette` 的前景色（`setForeground`），而样式在选中态用 `HighlightedText` 覆盖逐行前景色。要保住它只有两条路——把 delegate 请回来（已否决），或者给行加第二个视觉元素（§6b ①两轮都因此放弃）。**接受这个缺口**：颜色标签在关图标模式下的作用是扫视时区分，选中是瞬时态；而开着图标时（默认）选中态照样有色。

**dock 的最小宽度曾被 MRU 条顶死**：`QHBoxLayout` 把所有 chip 的自然宽度之和当作自己的最小宽度，并原样传导给整个 dock。量具 `tests/ux_probe.cpp` 实测：搜索框 47、树 56、按钮行 153，MRU 条 915，dock 整体 915。修法是把 MRU 装进横向滚动区切断传导，再按宽度自适应 chip 数量与宽度。**现在 dock 的机械下限是 `minimumSizeHint` 实测 87 逻辑像素**（此前这里写「约 120」是估的，没量过）；87 那一档树里基本读不出字，所以「能拖多窄」和「多窄还能用」不是一回事，后者取决于场景名长度——实测 200 宽时深度 1 的行还剩约 140px 文字区，英文长名会省略，MRU 则退成一枚 chip 加「⋯」。不给 dock 设人为下限：OBS 的原生列表也没有，用户把面板叠成标签页时窄是常态。

**图标开关反复过三次，最终落在「一个开关同时管文件夹与场景，默认开」**。第一版默认关，论证是"文件夹和场景都有图标则图标不说明任何事，关掉后有图标=文件夹才是真信号"，且 OBS 原生场景列表确实零图标——论证成立但**输给排版**：原生列表是平铺的、只有一种节点，而本插件的树在同一层同时放文件夹与场景。第二版改为默认开、但开关只管场景图标，这是错的：QTreeView 的缩进是 `(层级 + 根装饰) * indentation`，补不回缺失的图标栏，真机实测顶层场景名与顶层文件夹名差出整整一个图标宽（41 / 74 @150% DPI），而文件夹**内**的场景名反倒比其父文件夹名更靠左（66 / 74），层级在视觉上是反的。第三版给场景行塞等宽透明占位来对齐——对齐了，但关掉图标仍白占 24 物理像素，既没图标也没省地方。最终照 OBS 自己的做法（`SourceTreeItem.cpp:54-72`，分组图标与其他行图标同属一个 `iconsVisible` 开关，关掉时连 QLabel 都不创建）：一个开关管住两者，默认开。空文件夹的可识别性不再依赖图标——展开箭头由插件自绘，每个文件夹行都有（见下）。

同一个开关还曾连带改过**行高**：图标在时 QTreeView 按 16px 图标撑出 18px 行，图标关掉就退回字体决定的 15px，量一次开关整棵树重排一次。现在每行显式带 `setSizeHint(0, max(图标高, 字体高) + 2)`，两态都是 18，且跟着 OBS 的 Appearance/FontScale 走而不是写死像素。

**副画布场景点击无反馈曾是真缺陷**：`currentChanged` 无条件调 `switchToScene`，而该函数内部静默拒绝非主画布场景。真机日志里用户连点十次同两个副画布场景，屏幕上零变化。先修成「降级显示 + tooltip 说明去哪儿切」，2026-08-18 进一步改为**根本不显示**（见 §2）——一行点了没反应，无论怎么标注都是在为一个不该存在的行找补。`switchToScene`/`transitionToScene` 里的非主画布守卫保留：它挡的是 uuid 在画布间迁移这类竞态，属于入参前置检查，不是死代码。

**展开箭头与缩进导引线由插件自绘，不用 Qt 默认样式**：OBS 的主题文件里一条 `QTreeView` / `::branch` 规则都没有（它自己没有树控件，来源列表是 `QListView` 手工拼 widget），分支指示器因此落到 Qt 默认实现、用 `palette.dark()` 上色——深色主题下实测 rgb(27,27,27) 压 rgb(39,42,51)，对比度 **1.20:1**，同一行的文字是 12.68；而同一个近黑色在浅色主题下是 13.67，说明它根本不随主题变。改由 `AnchorTreeView::drawBranches` 取 `QPalette::Text` 自绘。自绘同时解决第二件事：Qt 只给 `hasChildren` 为真的行画箭头，空文件夹因此没有任何标记；自绘按 `RoleKind` 判断，空文件夹照样有箭头，只是压低透明度（190 → 110）。顺带画一条每层祖先的缩进导引线（透明度 34），因为关掉图标后深度只能靠缩进读。绘制路径里不查模型——`hasChildren` 走构建期缓存的 `RoleHasKids`，避免在 paint 期间让 `QSortFilterProxyModel` 创建内部映射。

**菜单里的当前项标示不能依赖 QAction 勾选**：带图标的 QAction，勾与图标抢同一列，在 OBS 样式表下勾被图标盖掉。颜色子菜单改用描边环；无图标的选项（如「最近使用」「图标」）用勾正常。

**⋯ 按钮不叠 Qt 的菜单角标，凡是「按钮 = 菜单」的地方一律显式 `InstantPopup`**：Qt 给每个挂了菜单的 QToolButton 在右下角再画一个小箭头，OBS 的主题只覆盖了 `QPushButton::menu-indicator`，QToolButton 那份照旧画。工具栏的 ⋯ 与 MRU 末尾的 ⋯ 本身就是「这里还有更多」的图形，两个记号挤在 25px 宽里被读成一个画坏了的图标。这两个按钮各带一条 `QToolButton::menu-indicator { image: none; width: 0px; }`——部件级样式表与应用级是叠加的，按钮其余外观仍走 OBS 主题。同一个按钮还踩过另一个坑：MRU 那个 ⋯ 没设 `popupMode`，默认 `DelayedPopup` 的单击只发 `clicked()` 而没人接住它，要按住才出菜单——界面上「按钮点了没反应」和「这个功能是坏的」长得一模一样，无法区分。

## 7. 保存与崩溃安全

- OBS 保存集合 → `on_save` 写 modules；加载 → `on_load` 读，`FINISHED_LOADING`/`SCENE_COLLECTION_CHANGED` 时重建
- 树变动后 2 秒防抖 `obs_frontend_save()`——崩溃最多丢 2 秒动作，原子性由 OBS 保存管线负责

## 8. 平台与 CI

obs-plugintemplate 官方模板。发行产物实测为：Windows x64 `.zip` / macOS universal `.pkg` / Linux `.deb`（另出 `-dbgsym.ddeb` 与一份源码 `source.tar.xz`）——**Linux 没有 tar.gz**，早先这里写的 `deb+tar.gz` 是照抄模板文档、未经核对。`buildspec.json` 锁 obs-deps 与 Qt 版本。**仅 OBS 33+**，Windows 安装包按 OBS 33 的新插件布局（`<plugins>/<module>/<module>.dll + data`）分发；OBS 32 用户留在 1.0.1。本地开发 Windows，三平台走 GitHub Actions。

**pin 策略：锁最老的受支持目标，不锁最新。** 当前 obs-studio 33.0.0 + Qt 6.11.1（obs-deps 2026-10-23）。对着 33.0.0 头文件编译，保证只调用整个 OBS 33.x 都存在的 API；Qt 6.11.1 是 OBS 33.0 自带的 Qt，插件因此能在 OBS 33 的运行时里加载。仅当支持范围移动或确需更新 API 时才抬 pin。OBS 33.0.1 在 Windows 上跑过加载/面板/搜索/切换、MRU 顺序、单击延迟模式、集合复制/切换/重命名 + 强杀、热键搜索流程、关闭日志，以及发布清单第 1–8、10–13、15–20 项；第 9 项不适用，第 14 项已于 33.0.0 全新配置上通过，真实自定义色对话框点选也已通过；第 18 项用走系统输入队列的注入按键重跑过，抓到一个热键拿不到键盘焦点的缺陷并修掉（浮动 dock 的顶层窗口没被激活），发版前又用真键盘上的物理按键按过一次，通过；第 21 项（安装与升级清理）也在 ProgramData 与便携版两种布局上通过。macOS 与 Linux 目标能在 CI 上编译打包，插件也没有任何平台相关代码，但至今没有人在这两个系统上把 OBS 带着它启动过；README 的「已知限制」里如实声明了这一点，别在发布材料里把「三平台出包」写成「三平台验证过」。

**插件清单 `manifest.json` 由 CMake 生成，不是静态文件。** OBS 33 的 `obs_module_load_metadata` 会读插件 data 目录下的这个文件；`display_name` 一旦存在就**压过** C 导出的 `obs_module_name()`，所以品牌名在这里定死为英文，界面里那个可本地化的名字由 dock 标题承担。名字、id、版本、网址全部从 `buildspec.json` 取，发版时不会漏改一处。完整取舍写在 `CMakeLists.txt` 生成它的那几行上方，此处不复述。

**OBS 33 新增公开 API 的取舍。** 对 dock 真正适用的很少：`obs_frontend_is_safe_mode_enabled()` 只对 first-party 插件有意义（第三方插件在安全模式根本不加载）；`obs_source_get_dark_icon`/`light_icon` 是 source 类型图标、`obs_frontend_copy_sceneitem` 是 scene item 剪贴板、`obs_canvas_video_active` 是画布输出状态、replay buffer 事件属回放缓冲——本 dock 没有对应界面，未接入。实际采用的是 `obs_module_unload` 的寿命约定：OBS 33 在 `OBS_FRONTEND_EVENT_EXIT` 之后立即销毁 frontend callbacks，因此 bridge 收到 EXIT 时停掉 2 秒保存定时器并置 `frontendAlive_ = false`；析构只做 libobs 侧的热键/信号清理，不再调用 `obs_frontend_remove_*`。正常退出前的 `saveAll()` 已把集合与热键落盘。真机日志里 OBS 自身的 SourceTreeModel、obs-websocket 仍可能各打一条 `with no callbacks`，不能算到插件头上。

## 9. 测试

- **单元**：`test_tree_store` 只链 `Qt6::Core`——不链 libobs，也不链 Qt Widgets，因而在任何装了 Qt 的机器上都能跑。覆盖三块——
  - `TreeStore`：序列化往返、load 清僵尸、会话内保僵尸、多选移动顺序、版本护栏原样写回、未归类不入 store
  - `planProjection`：僵尸跳过、未归类追加在尾、**表头只在「有未归类」且「调用方给了文案」时出现**（两者缺一就不该凭空多一条空标题）、名字取实时值、外来版本全平铺、畸形数据里重复 uuid 只渲染一行，以及**内容恒从 depth 0 起**——这一条锁的是「副画布不进树」在投影侧的表现：不因画布这个概念多出任何一行、也不多缩进一级
  - `readableOn`：八个预设色在深/浅两套背景、普通行/选中行两块上的图形 3:1 与文字 4.5:1 门槛，外加贴近背景的自定义色（`#101020` / `#FDFDD0`）与色相保持
- **UI 回归** `test_dock_ui`：真的 `TreeDock` + fake OBS，覆盖搜索状态、提示显隐、新建禁用、清空搜索后的折叠态、切换只改旧/新两行、`none` 模式单击立即切换，以及 MRU 按 uuid 取名
- **UI 量具** `tests/ux_probe.cpp`（`EXCLUDE_FROM_ALL`，不进 ctest）：离屏构造各部件，量 `minimumSizeHint` 与真实布局结果，用于回答"这个 dock 能被拖到多窄"这类问题。MRU 顶死 dock 最小宽度那个缺陷就是它量出来的
- **实时基准** `tests/bench_dock.cpp`（`EXCLUDE_FROM_ALL`，不进 ctest）：600 场景下打印平均 rebuild 与切场景耗时；`BENCH_NO_MRU` / `BENCH_NO_ICONS` 分别摘掉 MRU 与图标开销，便于归因
- **手动清单**（发布前）：复制集合 / 切换集合 / 重命名集合 / 强杀 OBS 四杀手场景 + Studio 模式 + 主题明暗切换

## 10. 生存风险声明

若 OBS 原生实现 RFP #5076，全品类插件归零。悬赏挂五年、四提案未落地，窗口期以年计。届时数据已在场景集合内，写导出迁移最容易。

## 11. 发布

### 对外文案

| 字段 | 值 |
|---|---|
| GitHub description | `OBS scene folders that survive collection copies and renames ｜ OBS 场景文件夹，复制改名集合都不丢` |
| homepage | `https://obsproject.com/forum/resources/sceneanchor.2666/`（论坛资源页） |
| topics | `obs-studio` `obs-plugin` `scene-organizer` `scene-tree` `folders` `streaming` `windows` `macos` `linux` |
| 社交预览图 | `assets/social-card.png`（1280×640），Settings → Social preview 上传 |
| 论坛资源页标题 | `SceneAnchor — Scene Folder Tree with Search & Colors` |

四条口径，改文案之前先过一遍：

- **description 必须中英双语且 ≤174 字符**（= 200 硬截断 − ` - rockbenben/scene-anchor`，仓库全名 23 字符）。
  它只有一个字段却要同时接住两种读者；超出的部分连同后半句一起被卡片和列表页截掉，
  所以英文在前——`README.md` 是英文，次要的那半句才是可以被截的。当前 88 字符。
- **topics 用途词与平台词在前，`qt6`/`cpp` 不放**——对使用者零信息量，和首屏不放
  Platform 徽章是同一个道理。
- **社交预览图上传即覆盖且旧图不可找回**，之后不要顺手「优化一下」。它和 README 首屏那张
  `docs/images/hero-*.webp` 不能互相替代：一个是信息流缩略图（要大字大色块），
  一个是给已经点进来的人看的真实界面（要细节）。
- **论坛标题自带「是什么」**，因为论坛列表只有一行、没有仓库名兜底；`description` 旁边
  永远跟着仓库名，可以省掉这次自我介绍。标题里放 Search 与 Colors 而不是「存在集合内」，
  是因为列表里读者比的是功能面，那个差异点要点进去才体会得到。

### 首屏图：真 OBS 截的，不是量具渲染的

`docs/images/hero-*.webp` 是浮窗 dock 的客户区实拍，1200×554 物理像素：外框摆成 1222×610，
裁掉 11px 边框与 44px 浮动标题栏，剩下的正好是搜索框上沿到工具栏下沿。
量具能渲染出同样的像素，但它不是「有人真的在用」的证据，所以这张图必须来自真进程。重拍一次要跨的坑：

- **演示集合用 `python tools/hero-collection.py` 生成**，不要凭截图手搭：上一版首屏图的那套
  场景名（直播 / 摄像素材 / 面部特写…）没留下配方，界面一改就得照着图反推一遍。文件夹名不能
  同时当场景名（会多出不该有的行），而未归类的场景要**不进树**才会画出「未归类 · 拖进文件夹」那条表头。
- **隔离配置用 `--portable`，但 portable 的配置根是相对工作目录的**（`../../config`）。
  所以工作目录要摆成 `<scratch>/bin/64bit`，并给 `<scratch>/data` 建一个指向安装目录的 junction，
  否则报 "Failed to find local data files"。
- **OBS 33 的便携包已经把核心模块放在 `<scratch>/core/`、资源放在 `<scratch>/data/`**，
  直接解官方 portable zip 即可；它不带用户装在 Program Files 里的第三方插件。
  测发布布局时把插件放进 `<scratch>/plugins/scene-anchor/`，与 OBS 33 的正式目录一致。
- 开发时也可以走 `OBS_PLUGINS_PATH` + `OBS_PLUGINS_DATA_PATH` 指向
  `build_x64/rundir/RelWithDebInfo`（两者同一个目录：OBS 自己往数据路径后拼 `/%module%`）。
  portable 模式会跳过 `%PROGRAMDATA%\obs-studio\plugins` 那条搜索路径，正好避开上一次装的旧版。
- **界面语言是 `user.ini` 的 `[General] Language`**，不是 `global.ini` 的 `Locale`——后者写了不生效。
  图标开关（`SceneIcons`）和停靠布局同样在 `user.ini` 里，改完要等 OBS 正常退出（强杀会写出
  崩溃哨兵，下次启动弹安全模式，而安全模式会禁用第三方插件，也就是我们自己）。
- **点按钮先用 UIA 拿矩形，再发一次真实点击**。对着缩放后的截图目测坐标会偏一两行；
  Qt 的 dock 浮动按钮在 UIA 里就叫 `Float`，浮起来之后 `MoveWindow` 按客户区尺寸调。
- **量坐标的空间要和取图的空间是同一个**。开发机这块副显示器开 150%，而编排用的 pwsh 进程是
  DPI-unaware（`SetProcessDpiAwarenessContext(PMv2)` 直接返回 false，因为清单已经定了），
  于是 `GetWindowRect` / UIA 给的是虚拟坐标，`Graphics.CopyFromScreen` 拿的是设备像素：
  同一次抓取里 dock 左边缘凭空右移 230px，图里混进隔壁窗口。踩过的两条弯路——
  `PrintWindow` 把 Qt 窗口渲染成按同一比例缩小的位图（右侧留一条黑边），
  以及按 UIA 数字直接抓——都不是 1:1 的像素。可用的做法：**把 dock 摆到 100% 缩放的显示器上，
  用 Windows PowerShell（它是 system-DPI-aware，坐标即物理）同时负责摆放与抓取**，
  抓之前在窗口中心做一次 `WindowFromPoint` 命中校验，被别的东西盖住就报错而不是出一张脏图。

### 许可证：GPL-2.0-or-later 是义务，不是偏好

`libobs` 的头文件写的是 GPL **v2 or later**，且 obs-studio 全仓库没有任何链接例外
（Qt 那种 LGPL 动态链接豁免，OBS 没有）。插件把 libobs 与 obs-frontend-api 链进同一个
DLL，分发出去的二进制就是衍生作品，只能按 GPL-2.0+ 分发。OBS 论坛的资源政策把这条写成了
准入条件：*"Any proper plugin that links with OBS Studio is subject to the GPL v2.0+ …
This means that a plugin must have the source code available in compliance with the license."*

**MIT 在这里是个陷阱而不是选项**：MIT 与 GPL 兼容，你确实可以给自己的源文件挂 MIT 头，
但分发的 DLL 仍受 GPL 约束——结果是仓库标着 MIT、用户拿到的东西却不是，门面在骗人，
还换不来任何实际自由度。

**声明方式**：我们自己的 11 个源文件用 `SPDX-License-Identifier: GPL-2.0-or-later`
两行头；模板生成的 `plugin-support.h` 保留它自带的完整声明块（语义等价，且改了下次同步
模板还会回来）。`LICENSE` 是 GPLv2 正文——v2 与 v2-or-later 共用同一份文本，「or later」
活在各文件的声明里，所以 **GitHub 侧栏会显示 "GPL-2.0"**，obs-plugintemplate 自己就是
这个状态，不是错。

### Slogan（中英各自成立，围绕 anchor 的字面含义，不直接互译）

| 位置 | 文案 |
|---|---|
| EN | **Scene folders that stay put.** |
| 中 | **文件夹放在哪就留在哪。** |

取这句的理由：它同时命中 §1 的两个差异点（树存在集合内故复制不丢；只用公开 API 故升级不死），
且不用 "anchor" 这个词就把锚的意思说完了。中文没有译成「场景文件夹，放哪就在哪」那种对仗句，
是因为主语换成「文件夹」后更贴近用户实际担心的东西——他担心的不是「场景」跑掉，是自己整理的
那层结构没了。**不写「最强 / 最好用的场景树插件」这类无法证伪的话。**

README 首屏那句一句话（`Folder tree for the OBS scene list — …`）与 slogan 分工不同：
slogan 管气质，一句话管事实与检索词，两者不互相复述。改动其一时回头看另一处是否还成立。
