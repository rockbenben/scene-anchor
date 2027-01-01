// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "tree_dock.h"
#include "tree_view.h"
#include "contrast.h"
#include "obs_bridge.h"
#include <QColor>
#include <QDockWidget>
#include <QFont>
#include <QFrame>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QShortcut>
#include <QStyleHints>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QTimer>
#include <QToolButton>
#include <QVector>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <climits>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.h>
#include <plugin-support.h>
#include <util/bmem.h>

// Task 12 fix round 1：单一中性灰在 OBS 内建主题上量过 WCAG 对比度不达标——
// #8a8a8a 对 Yami light(#E5E5E5) 背景仅 2.74:1，达不到图形元素 3:1 的门槛
// （Yami dark 4.15:1 达标）。两套主题各配一色：暗色主题 #d0d0d0（对 Yami dark
// 背景 9.29:1，Yami.obt 有明确的 QAbstractItemView 背景规则，Yami_Light.ovt
// extends 它只换 --grey6，两者的树视图背景都已核实），亮色主题 #4a4a4a（对
// Yami light 背景 7.04:1，同样核实过）。以上两个数字是实测，不是推断。
// fix round 3（最终整支审查 Important）：选色不再靠 obs_frontend_is_theme_dark()。
// 该函数返回的是 OBSTheme::isDark，解析自主题文件的 dark: 键；System.obt 没有这个键，
// 该成员留在未初始化状态，返回值不可信。Windows 下 OBS 在 System 主题保留原生 Qt 样式，
// 树视图背景实际跟着系统深浅色模式走的是 Qt 原生 palette，不是主题文件——用
// is_theme_dark() 选色在 System 主题下用的是一个跟真实背景无关的信号，曾经导致
// #4a4a4a 深色字形糊在近黑背景上，约 1.9:1，远低于门槛。
// 现在改问 view_ 实际画在什么背景上：view_->palette().color(QPalette::Base).lightness() < 128
// 判暗——这对 Yami / Yami Light / System 一视同仁，因为问的是背景本身而非猜它属于哪个主题。
// 上面两个对比度数字仍然只对 Yami dark/light 两套背景实测过；System 下的实际背景色没有
// 对应的实测数字可引用，但选择逻辑已经不再依赖"这是不是 System"这个判断本身，
// 这层不确定性不再影响选对哪套图标，只是没有一个具体比值可以写在这里。
static QIcon anchorIcon(const char *file)
{
	// 按文件名缓存：深浅两套是不同文件，THEME_CHANGED 自然会取到另一套；
	// 之前每次 rebuild 都要重新读盘六次。
	static QHash<QByteArray, QIcon> cache;
	const QByteArray key(file);
	auto it = cache.constFind(key);
	if (it != cache.constEnd())
		return it.value();
	char *path = obs_module_file(file);
	QIcon icon(QString::fromUtf8(path ? path : ""));
	bfree(path);
	cache.insert(key, icon);
	return icon;
}

static QIcon anchorFolderIcon(bool dark)
{
	return anchorIcon(dark ? "icons/folder_dark.svg" : "icons/folder_light.svg");
}
static QIcon anchorSceneIcon(bool dark)
{
	return anchorIcon(dark ? "icons/scene_dark.svg" : "icons/scene_light.svg");
}
static QIcon anchorPlusIcon(bool dark)
{
	return anchorIcon(dark ? "icons/plus_dark.svg" : "icons/plus_light.svg");
}
static QIcon anchorTrashIcon(bool dark)
{
	return anchorIcon(dark ? "icons/trash_dark.svg" : "icons/trash_light.svg");
}
static QIcon anchorDotsIcon(bool dark)
{
	return anchorIcon(dark ? "icons/dots_dark.svg" : "icons/dots_light.svg");
}

// Qt 给每个挂了菜单的 QToolButton 在右下角再画一个小箭头（OBS 的主题只覆盖了
// QPushButton 的那一份）。这两个按钮自己长得就是 ⋯，已经表示"这里还有更多"，
// 两个记号挤在 25px 宽里会被读成一个画坏的图形。菜单是单击展开的，箭头纯属重复提示。
// 只加这一条子控件规则：部件级样式表与 OBS 的应用级样式表是叠加的，按钮其余外观仍走主题。
void TreeDock::hideMenuIndicator(QToolButton *btn)
{
	btn->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }"));
}

// 颜色标签的呈现方式换过三轮，记录下来免得有人再走一遍：
// ① Qt::BackgroundRole 铺满整行 —— 与选中高亮抢同一个视觉通道，带色行看起来像被选中。
// ② 左侧独立色带 —— 近了和图标粘成一坨，远了又飘成孤立的一列；中间没有好位置，
//    而且为了腾出槽位必须两遍绘制（样式表 padding 对自定义 delegate 无效），
//    代价是一整个 delegate 加一套坐标假设，其中一条假设还错了、把带子画到了展开箭头上。
// ③ 现在：直接给该行**已有的图标**染色。不新增任何元素，因而不存在远近问题；
//    一个饱和色图标夹在一列灰图标里非常扎眼，扫视效率反而比细色带高。
//    删掉了 ColorBarDelegate 及其全部坐标常量。
static QIcon tintedIcon(const QIcon &src, const QColor &c)
{
	QPixmap pm = src.pixmap(QSize(16, 16));
	if (pm.isNull())
		return src;
	QPainter p(&pm);
	p.setCompositionMode(QPainter::CompositionMode_SourceIn); // 只染不透明像素，保留字形轮廓
	p.fillRect(pm.rect(), c);
	p.end();
	return QIcon(pm);
}

TreeDock::TreeDock()
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(2);

	search_ = new QLineEdit(this);
	search_->setPlaceholderText(QString::fromUtf8(obs_module_text("SceneAnchor.Search")));
	search_->setAccessibleName(search_->placeholderText());
	search_->setClearButtonEnabled(true);
	lay->addWidget(search_);

	// 回车 = 切到第一个匹配的场景。没有这个的话搜索只兑现了一半：焦点在 QLineEdit 里时
	// 方向键是移动光标而不是移动选中项，用户必须回到鼠标去点结果。配上聚焦搜索框的全局
	// 热键（ObsBridge::registerHotkeys），键盘全程是「热键 → 打两个字 → 回车」。
	// 取"第一个匹配"用的是代理模型的可见顺序，即用户眼里从上往下第一条场景行；
	// 画布表头与文件夹跳过——它们不是可切换的东西。
	connect(search_, &QLineEdit::returnPressed, this, [this] {
		if (search_->text().isEmpty())
			return;
		auto *b = ObsBridge::get();
		// 走 QTreeView::indexBelow 而不是自己递归模型：indexBelow 给的是**视图可见顺序**，
		// 折叠起来的文件夹里的子项不会被走到。自己做深度优先会钻进折叠的文件夹，
		// 把节目切到一个屏幕上根本看不见的场景（过滤期间用户仍可手动折叠，
		// 而 expandWrite 在过滤时被抑制，所以视图确实折叠了、store 却不知道）。
		// 顺带省掉一个 std::function 和 <functional>。
		for (QModelIndex i = proxy_->index(0, 0, QModelIndex()); i.isValid(); i = view_->indexBelow(i)) {
			QStandardItem *it = itemAtSourceIndex(i);
			if (!it || it->data(RoleKind).toInt() != RowPlan::Scene)
				continue; // 文件夹不可切换
			// 用 transitionToScene 而非 switchToScene：右键「转场到此场景」与双击默认行为
			// 都走转场，回车若硬切，同一个 dock 里键盘和鼠标会给出不同的上画面效果。
			b->transitionToScene(it->data(RoleUuid).toString());
			return;
		}
	});
	// Esc 清空搜索。QLineEdit 自己不处理 Esc，而清空是这里唯一合理的期待。
	// WidgetShortcut 作用域：只在搜索框有焦点时生效，不抢 OBS 全局的 Esc。
	auto *escClear = new QShortcut(QKeySequence(Qt::Key_Escape), search_);
	escClear->setContext(Qt::WidgetShortcut);
	connect(escClear, &QShortcut::activated, search_, &QLineEdit::clear);
	// 全局热键把焦点送进来（热键回调已在 ObsBridge 侧排队到本线程）
	connect(ObsBridge::get(), &ObsBridge::focusSearchRequested, this, [this] {
		// 必须先让 dock 露出来。OBS 把我们的 widget 包在 OBSDock 里且注册时就 setVisible(false)
		// （OBSStudioAPI.cpp:342-350）；若用户把它关掉或与别的 dock 叠成标签页，
		// 对隐藏 widget 调 setFocus 只会记下"待获得焦点"，不会真的拿到键盘焦点——
		// 表现为"按了热键什么也没发生"，且无任何日志。
		if (auto *dw = qobject_cast<QDockWidget *>(parentWidget())) {
			dw->show();
			dw->raise();
		}
		// ActiveWindowFocusReason + 显式激活顶层窗口，缺一不可：OBS 33 起 dock 注册时就被
		// setFloating(true)，我们的 widget 因此待在自己的顶层窗口里。对非活跃顶层窗口的部件
		// 调 setFocus 只会记下"该窗口内谁持有焦点"，系统键盘焦点仍留在 OBS 主窗口——
		// 实测表现为热键按下去毫无反应，紧接着打字也进不了搜索框。
		// 只换 reason 不够：Qt 并不会因此激活窗口（实测 isActiveWindow() 仍为 false），
		// 必须自己 activateWindow()。dock 模式下顶层就是 OBS 主窗口，多这一步无害。
		search_->window()->activateWindow();
		search_->setFocus(Qt::ActiveWindowFocusReason);
		search_->selectAll(); // 直接打字即替换上次的关键词
	});

	// MRU 条包在横向滚动区里。不这么做的话，QHBoxLayout 会把所有 chip 的自然宽度之和
	// 当成自己的最小宽度，再原样传导给整个 dock（量具实测 915px，见 kMruChipMax 注释）。
	// 滚动区把这条链切断：dock 的最小宽度回落到树视图自己的 56px 量级。
	mruBar_ = new QWidget();
	mruLayout_ = new QHBoxLayout(mruBar_);
	mruLayout_->setContentsMargins(4, 0, 4, 0);
	mruLayout_->setSpacing(2);
	mruLayout_->addStretch();
	mruScroll_ = new QScrollArea(this);
	mruScroll_->setWidget(mruBar_);
	mruScroll_->setWidgetResizable(true);
	mruScroll_->setFrameShape(QFrame::NoFrame);
	mruScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	mruScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	mruScroll_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
	lay->addWidget(mruScroll_);

	view_ = new AnchorTreeView(this);
	model_ = new AnchorModel(this);
	proxy_ = new QSortFilterProxyModel(this);
	proxy_->setSourceModel(model_);
	proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
	proxy_->setRecursiveFilteringEnabled(true);
	view_->setModel(proxy_);
	view_->setHeaderHidden(true);
	view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
	// 缩进：默认 20 在窄 dock 里太宽（一级子项文字要缩进约 62px，直接吃掉场景名可读长度），
	// 但先前一路砍到 12 又走过头——配合当时去掉的场景图标，层级几乎看不出来，整列表读起来是平的。
	// 16 是两者之间：层级仍可辨，横向开销比默认小两成。
	view_->setIndentation(16);
	// 每行都设了同一个 sizeHint；告诉视图行高一致，Qt 可跳过逐行量高，
	// 600 场景时重建与滚动都更省。
	view_->setUniformRowHeights(true);
	// 显式定图标尺寸，别让渲染尺寸随平台样式的默认值漂移——树的左边界是按它算的。
	view_->setIconSize(QSize(16, 16));
	// Task 7 刻意不设 EditTriggers/ItemIsEditable：当时没有 itemChanged 处理器，F2 打开的是 Qt
	// 内建的真实编辑器，输入的文字只进 QStandardItem、不落 store 也不改 OBS，下一次 rebuild 就
	// 静默蒸发——用户看到的是「改名成功了然后自己变回去」。本任务接上 itemChanged（见下方
	// connect）后一并打开，只用 F2 触发（不用单击/双击触发，双击已被行为设置项占用）。
	view_->setEditTriggers(QAbstractItemView::EditKeyPressed);
	view_->setContextMenuPolicy(Qt::CustomContextMenu);
	view_->setDragDropMode(QAbstractItemView::InternalMove);
	view_->setDefaultDropAction(Qt::MoveAction);
	view_->setDropIndicatorShown(true);
	lay->addWidget(view_, 1);

	// 空状态引导。没有任何文件夹时，这个 dock 看起来和 OBS 原生场景列表一模一样，
	// 没有任何东西提示"可以建文件夹"——真机上用户装了一整天都没建过一个。
	// 建了第一个文件夹后自动消失，不需要"不再提示"的开关。
	hint_ = new QLabel(QString::fromUtf8(obs_module_text("SceneAnchor.EmptyHint")), this);
	hint_->setWordWrap(true);
	hint_->setAlignment(Qt::AlignCenter);
	hint_->setForegroundRole(QPalette::PlaceholderText);
	hint_->setContentsMargins(10, 6, 10, 6);
	// 限高必须随 dock 高度走，不能写死。此前写死 64px，真机实测在 120 逻辑像素宽下
	// 中文提示需要 96px，于是被从句子中间裁断（屏幕上只剩「还没有文件夹 —— 用下方的
	// 文件夹按钮新」），后半句「建一个，再把场景拖进去」整段消失——裁一半的引导比
	// 不给引导更糟。而更长的译文（pt-BR 108 字符、fr-FR 112 字符）需要的还要多，
	// 任何写死的数都服务不了全部语言。
	// 改成占 dock 高度的三分之一：树永远保住三分之二，底部工具栏也绝不会被挤出去
	// （布局里只有 view_ 有 stretch，先被压缩的是它）。实际高度在 resizeEvent 里更新。
	updateHintCap();
	hint_->setVisible(false); // 由 rebuild() 按文件夹数量决定
	lay->addWidget(hint_);

	// 过滤态的一句话状态。两件事此前在界面上完全没有交代：搜不到东西时树整块空掉
	// （看起来像插件坏了），以及搜索中拖拽被禁（这是有意的，见 textChanged 里的注释，
	// 但用户只觉得「拖不动」）。放在树下面而不是弹提示：它是状态，不是事件。
	status_ = new QLabel(QString(), this);
	status_->setWordWrap(true);
	status_->setAlignment(Qt::AlignCenter);
	status_->setForegroundRole(QPalette::PlaceholderText);
	status_->setContentsMargins(10, 4, 10, 4);
	status_->setVisible(false);
	lay->addWidget(status_);

	auto *btnRow = new QHBoxLayout();
	btnRow->setContentsMargins(4, 0, 4, 4);
	// 三个按钮此前是「文字 + / SVG 文件夹 / 文字 -」的混搭：两个字形与一个图标并排，
	// 且 '-' 是普通连字符，视觉重量远轻于 '+'。统一成同一套 16×16 实心图标，
	// 与两个行图标同源、同主题判定（见 rebuild()），不再有字形与图标混排。
	btnAddScene_ = new QToolButton(this);
	btnAddScene_->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.AddScene")));
	btnAddScene_->setAccessibleName(btnAddScene_->toolTip());
	btnAddFolder_ = new QToolButton(this);
	// fix round 2：图标改到 rebuild() 里跟两个行图标一起取（同一次主题判定），
	// 不在这里单独设一次——那次设定会在 THEME_CHANGED 之后再也不刷新，见 rebuild() 内注释。
	btnAddFolder_->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.AddFolder")));
	btnAddFolder_->setAccessibleName(btnAddFolder_->toolTip());
	btnRemove_ = new QToolButton(this);
	btnRemove_->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Remove")));
	btnRemove_->setAccessibleName(btnRemove_->toolTip());
	btnSettings_ = new QToolButton(this);
	btnSettings_->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Settings")));
	btnSettings_->setAccessibleName(btnSettings_->toolTip());
	btnSettings_->setPopupMode(QToolButton::InstantPopup);
	hideMenuIndicator(btnSettings_);
	// 「造」的两枚与「毁」的一枚之间加一条分隔：此前三个 25×25 的按钮同权重并排，
	// 而其中一枚点下去对文件夹是静默解散结构、对场景是弹确认框——后果最重的那个
	// 长得和最轻的一样。删除键同时换成垃圾桶形（'-' 容易被读成「折叠」）。
	// 右侧的 ⋯ 是行为/显示开关的第二个入口：它们此前只在「对着树空白处右键」时
	// 才摸得到，而 dock 上没有任何线索指向那里。
	auto *sep = new QFrame(this);
	sep->setFrameShape(QFrame::VLine);
	sep->setFixedHeight(18);
	btnRow->addWidget(btnAddScene_);
	btnRow->addWidget(btnAddFolder_);
	btnRow->addSpacing(4);
	btnRow->addWidget(sep);
	btnRow->addSpacing(4);
	btnRow->addWidget(btnRemove_);
	btnRow->addStretch();
	btnRow->addWidget(btnSettings_);
	lay->addLayout(btnRow);
	// 菜单在弹出前现建：三个开关的勾选态与双击模式都是即时值，构造时填一次就会常驻旧值。
	auto *settingsMenu = new QMenu(btnSettings_);
	settingsMenu->setToolTipsVisible(true); // 选中即切换的 tooltip 是这里唯一的解释
	connect(settingsMenu, &QMenu::aboutToShow, this, [this, settingsMenu] {
		settingsMenu->clear();
		buildSettingsMenu(*settingsMenu);
	});
	btnSettings_->setMenu(settingsMenu);

	auto *b = ObsBridge::get();
	connect(b, &ObsBridge::collectionChanging, this, [this] {
		QScopedValueRollback<bool> guard(rebuilding_, true);
		clickSwitchTimer_.stop();
		pendingClickUuid_.clear();
		pendingEditKey_.clear();
		resetRows_ = true;
		delete std::exchange(collection_, nullptr);
		setEnabled(false);
		if (mruMoreMenu_)
			mruMoreMenu_->close();
		refreshMru();
	});
	connect(b, &ObsBridge::collectionReady, this, &TreeDock::bindCollection);
	if (!b->changingCollection())
		bindCollection();
	connect(view_, &QTreeView::customContextMenuRequested, this, &TreeDock::onContextMenu);

	// 搜索实时过滤：接上 Task 7 建好但从未生效的 proxy_ 过滤器，第一次让视图行号与源模型行号分离。
	connect(search_, &QLineEdit::textChanged, this, [this](const QString &t) {
		proxy_->setFilterFixedString(t);
		if (!t.isEmpty()) {
			view_->expandAll(); // 命中项的父链全开，肉眼可见
			// 过滤中禁拖。风险不在算术（placedCount/destIndex 全程走 QStandardItem 的源模型坐标，
			// 不受代理影响），而在语义：递归过滤会让文件夹可见而部分子项隐藏，「拖到这两个可见行
			// 之间」映射回源位置后可能不是用户看到的位置。NoDragDrop 按 Qt 文档契约不支持拖放，
			// 三个 DnD 覆写因而不会被调用——具体由哪一层拦下未经源码确认（obs-deps 的 Qt 只有
			// 头文件与库，无 .cpp），但对外可观察的保证一致。
			view_->setDragDropMode(QAbstractItemView::NoDragDrop);
			updateStatus();
			updateHintCap();
		} else {
			view_->setDragDropMode(QAbstractItemView::InternalMove);
			updateStatus();
			updateHintCap();
			restoreExpansion();
		}
	});

	// F2/菜单改名提交 → 落到 store（Folder）或 OBS（Scene）。rebuilding_ 在这里不是防重入的
	// 惯例性防线，而是承重的：QStandardItemModel 把任何一次 setData 的 dataChanged 都转发成
	// itemChanged(QStandardItem*)，不按 role 过滤——setFont（FontRole）、setIcon、着色
	// 都会触发它，不只是文字改名。onSceneStateChanged() 的字体高亮就会经这条路径落到下面，
	// 若不挡住会被 Scene 分支当成一次真实改名提交给 OBS（Critical，最终整支审查发现，
	// 该函数内有说明）。Scene 分支另外比对 OBS 当前实时名字做第二道防线——两者互补，
	// 不是同一道防线的重复：rebuilding_ 防的是"这次 setData 发生在我们自己已知的重建/
	// 高亮过程里"，名字比对防的是"就算 rebuilding_ 意外没罩住，文本也没真的变"。
	connect(model_, &QStandardItemModel::itemChanged, this, [this](QStandardItem *it) {
		if (rebuilding_)
			return;
		auto *bb = ObsBridge::get();
		const int kind = it->data(RoleKind).toInt();
		if (kind == RowPlan::Folder) {
			const QString cv = it->data(RoleCanvas).toString();
			const NodePath p = pathOfItem(it);
			const QString name = it->text().trimmed();
			const auto *cur = bb->store.nodeAt(cv, p);
			if (!cur || cur->key() != it->data(RoleKey).toString() || name.isEmpty() || cur->name == name) {
				if (!cur || cur->name != it->text())
					bb->needsRebuild();
				return;
			}
			bb->applyTreeOp(obs_module_text("SceneAnchor.Undo.RenameFolder"),
					[&] { return bb->store.renameFolder(cv, p, name); });
		} else if (kind == RowPlan::Scene) {
			// 第二道防线（见上方注释）：文本跟 OBS 里的实时名字比对，一样就短路，不当改名提交。
			// 这样即便本次 itemChanged 不是来自真的改名（字体高亮之类），也不会误发一次
			// obs_source_set_name——不依赖 rebuilding_ 这一道防线独自扛住。
			const QString uuid = it->data(RoleUuid).toString();
			const QString text = it->text();
			obs_source_t *s = obs_get_source_by_uuid(uuid.toUtf8().constData());
			const QString live = s ? QString::fromUtf8(obs_source_get_name(s)) : QString();
			if (s)
				obs_source_release(s);
			if (live == text)
				return;
			bb->renameScene(uuid, text);
		}
	});

	// 展开态回写 store（用户手动展开/折叠；重建与过滤中忽略）
	auto expandWrite = [this](const QModelIndex &pi, bool exp) {
		if (rebuilding_ || !search_->text().isEmpty())
			return;
		QStandardItem *it = itemAtSourceIndex(pi);
		if (!it)
			return;
		const QString cv = it->data(RoleCanvas).toString();
		const int kind = it->data(RoleKind).toInt();
		if (kind != RowPlan::Folder)
			return;
		const NodePath p = pathOfItem(it);
		ObsBridge::get()->silentTreeOp([cv, p, exp] { ObsBridge::get()->store.setExpanded(cv, p, exp); });
	};
	connect(view_, &QTreeView::expanded, this, [expandWrite](const QModelIndex &i) { expandWrite(i, true); });
	connect(view_, &QTreeView::collapsed, this, [expandWrite](const QModelIndex &i) { expandWrite(i, false); });

	// 单击/键盘选中 → 切换（原生行为：非 studio 切 program，studio 设预览）。
	// 副画布场景的拒绝已下沉进 ObsBridge::switchToScene 内部（R-15），这里直接调用即可。
	//
	// 可关：这里是 currentChanged，方向键路过的**每一行**都会切一次直播画面。原生场景列表
	// 也是这个行为，但那个列表只用来切换；本 dock 还要拖拽/改名/上色，导航与操作共用一个
	// 控件——把末尾的场景拖进文件夹，方向键走 8 行就是 8 次直播切换。默认保持开（匹配原生，
	// 且把原生场景 dock 关掉、拿本 dock 当场景列表的人需要它），整理时可临时关掉。
	// 关掉后仍可用双击（模式为「转场」时）或右键「切换」明确切换，不会失去切换手段。
	clickSwitchTimer_.setSingleShot(true);
	connect(&clickSwitchTimer_, &QTimer::timeout, this, [this] {
		const QString uuid = pendingClickUuid_;
		pendingClickUuid_.clear();
		if (!uuid.isEmpty())
			ObsBridge::get()->switchToScene(uuid);
	});
	connect(view_, &QTreeView::pressed, this, [this] {
		clickSwitchTimer_.stop();
		pendingClickUuid_.clear();
	});
	connect(view_->selectionModel(), &QItemSelectionModel::currentChanged, this,
		[this](const QModelIndex &cur, const QModelIndex &) {
			clickSwitchTimer_.stop();
			pendingClickUuid_.clear();
			if (rebuilding_)
				return;
			updateRemoveTooltip();
			if (!cur.isValid())
				return;
			if (!ObsBridge::get()->option(kOptSelectSwitches.key, kOptSelectSwitches.def))
				return;
			// 左键按住先只选中，切画面留到松手后的 clicked（见下）；右键只打开菜单，不切。
			// 否则按下开始拖一个场景、或右键点开整理菜单的那一刻，直播画面就已经切走了。
			if (QGuiApplication::mouseButtons() & (Qt::LeftButton | Qt::RightButton))
				return;
			QStandardItem *it = itemAtSourceIndex(cur);
			if (it && it->data(RoleKind).toInt() == RowPlan::Scene)
				ObsBridge::get()->switchToScene(it->data(RoleUuid).toString());
		});

	// 左键点击的切换点：松手且没有发生过拖拽。方向键走上面的 currentChanged；右键不切换。
	connect(view_, &QTreeView::clicked, this, [this](const QModelIndex &idx) {
		if (rebuilding_)
			return;
		auto *anchorView = static_cast<AnchorTreeView *>(view_);
		if (anchorView->dragging())
			return;
		auto *b = ObsBridge::get();
		if (!b->option(kOptSelectSwitches.key, kOptSelectSwitches.def))
			return;
		// Ctrl/Shift 点选是在拼多选，不是在切节目；也不能给延迟切换计时器留活。
		if (QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
			return;
		QStandardItem *it = itemAtSourceIndex(idx);
		if (!it || it->data(RoleKind).toInt() != RowPlan::Scene)
			return;
		const QString uuid = it->data(RoleUuid).toString();
		// clicked 对当前行也会发；重复对同一个节目/预览场景调用会重放转场（OBS 非 Studio
		// 的 SetCurrentScene 没有同场景早退）。但“选中了但还没切过去”的场景——例如刚拖完
		// 的场景——必须还能靠一次点击切过去，所以只跳过同一个节目/预览，而不是跳过所有
		// 已选中的行。Studio 下节目场景仍可用来设预览；只跳过已经是预览的那个。
		if (uuid == b->currentPreviewUuid())
			return;
		if (b->currentPreviewUuid().isEmpty() && uuid == b->currentSceneUuid())
			return;
		// 双击模式为 none 时不存在"第二下"要保护的动作，单击可以立即切换，
		// 不必白等一个双击间隔。
		if (b->doubleClickMode() == QLatin1String("none")) {
			clickSwitchTimer_.stop();
			pendingClickUuid_.clear();
			b->switchToScene(uuid);
			return;
		}
		// 先不切：双击的第一下也是 clicked，立即切会触发 rebuild，把第二下要用的
		// 索引（尤其 Rename 的 view_->edit）作废。等过一个系统双击间隔再切。
		pendingClickUuid_ = uuid;
		clickSwitchTimer_.setInterval(QGuiApplication::styleHints()->mouseDoubleClickInterval());
		clickSwitchTimer_.start();
	});

	connect(view_, &QTreeView::doubleClicked, this, [this](const QModelIndex &pi) {
		clickSwitchTimer_.stop();
		pendingClickUuid_.clear();
		QStandardItem *it = itemAtSourceIndex(pi);
		if (!it || it->data(RoleKind).toInt() != RowPlan::Scene)
			return;
		auto *b = ObsBridge::get();
		const QString mode = b->doubleClickMode();
		if (mode == QLatin1String("transition"))
			b->transitionToScene(it->data(RoleUuid).toString());
		else if (mode == QLatin1String("rename"))
			view_->edit(pi); // Task 10 加 ItemIsEditable 前，非编辑态下这是无操作
	});

	connect(btnAddFolder_, &QToolButton::clicked, this, [this] {
		if (!search_->text().isEmpty())
			return;
		auto *bb = ObsBridge::get();
		// 落位：选中 folder → 其内末尾；选中 scene(placed) → 同级其后；否则根末尾
		QString canvas = bb->liveCanvases().empty() ? QString() : bb->liveCanvases().front().uuid;
		NodePath parent;
		int index = INT_MAX;
		if (view_->currentIndex().isValid()) {
			QStandardItem *it = itemAtSourceIndex(view_->currentIndex());
			canvas = it->data(RoleCanvas).toString();
			const NodePath p = pathOfItem(it);
			if (it->data(RoleKind).toInt() == RowPlan::Folder) {
				parent = p;
			} else if (it->data(RolePlaced).toBool() && !p.empty()) {
				parent.assign(p.begin(), p.end() - 1);
				index = p.back() + 1;
			}
		}
		if (canvas.isEmpty())
			return;
		addFolder(canvas, parent, index);
	});

	connect(btnAddScene_, &QToolButton::clicked, this, [this] {
		if (!search_->text().isEmpty())
			return;
		auto *bb = ObsBridge::get();
		const auto live = bb->liveCanvases();
		if (live.empty())
			return;
		QString canvas = live.front().uuid;
		NodePath folder;
		if (view_->currentIndex().isValid()) {
			QStandardItem *it = itemAtSourceIndex(view_->currentIndex());
			if (it->data(RoleKind).toInt() == RowPlan::Folder) {
				canvas = it->data(RoleCanvas).toString();
				folder = pathOfItem(it);
			}
		}
		if (canvas != live.front().uuid)
			return; // 副画布不建场景（无切换语义）
		bb->createSceneInFolder(canvas, folder);
	});

	connect(btnRemove_, &QToolButton::clicked, this, [this] {
		if (!view_->currentIndex().isValid())
			return;
		QStandardItem *it = itemAtSourceIndex(view_->currentIndex());
		auto *bb = ObsBridge::get();
		const int kind = it->data(RoleKind).toInt();
		if (kind == RowPlan::Folder) {
			// 文件夹删除永不删场景：场景回未归类（spec delta 3）
			const QString cv = it->data(RoleCanvas).toString();
			const NodePath p = pathOfItem(it);
			bb->applyTreeOp(obs_module_text("SceneAnchor.Undo.RemoveFolder"),
					[&] { return bb->store.removeNode(cv, p); });
		} else if (kind == RowPlan::Scene) {
			const QString uuid = it->data(RoleUuid).toString();
			const auto generation = bb->generation();
			if (QMessageBox::question(
				    this, QString::fromUtf8(obs_module_text("SceneAnchor.Menu.RemoveScene")),
				    QString::fromUtf8(obs_module_text("SceneAnchor.ConfirmRemove")).arg(it->text())) ==
				    QMessageBox::Yes &&
			    generation == bb->generation())
				bb->removeSceneWithUndo(uuid);
		}
	});

	obs_log(LOG_INFO, "dock constructed");
}

void TreeDock::bindCollection()
{
	auto *b = ObsBridge::get();
	collection_ = new QObject(this);
	// 编辑提交和拖放都可能在 Qt 的模型通知栈中触发同步。必须排队，避免代理仍在
	// 使用旧索引时移除行（曾引发 qt6gui 访问违例）。libobs 的改名信号还可能来自其他线程。
	// 创建和复制等操作可能同时收到 store 和前端的通知，同一轮只投影一次。
	auto *sync = new QTimer(collection_);
	sync->setSingleShot(true);
	connect(b, &ObsBridge::needsRebuild, collection_, [sync] {
		if (!sync->isActive())
			sync->start(0);
	});
	connect(sync, &QTimer::timeout, this, &TreeDock::rebuild);
	connect(
		b, &ObsBridge::sceneRenamed, collection_, [this](const QString &id) { onSceneRenamed(id); },
		Qt::QueuedConnection);
	connect(b, &ObsBridge::sceneStateChanged, collection_, [this] { onSceneStateChanged(); });
}

void TreeDock::addFolder(const QString &canvas, const NodePath &parent, int index)
{
	if (!search_->text().isEmpty())
		return;
	auto *b = ObsBridge::get();
	NodePath createdPath;
	bool created = false;
	b->applyTreeOp(obs_module_text("SceneAnchor.Undo.AddFolder"), [&] {
		created = b->store.insertFolder(canvas, parent, index,
						QString::fromUtf8(obs_module_text("SceneAnchor.NewFolder")),
						&createdPath);
		return created;
	});
	if (!created)
		return;
	// 新建的文件夹先选中再进入改名：否则它只是树里多出一行叫「新文件夹」的东西，
	// 用户得自己发现 F2/右键改名——连续点两次就得到两个一模一样的行。
	pendingEditKey_ = b->store.nodeAt(canvas, createdPath)->key();
}

void TreeDock::updateCreateAvailability()
{
	if (!btnAddScene_ || !btnAddFolder_)
		return;
	const bool can = search_->text().isEmpty();
	const QString blocked = QString::fromUtf8(obs_module_text("SceneAnchor.FilterNoDrag"));
	auto apply = [&](QToolButton *b, const QString &normal) {
		b->setEnabled(can);
		const QString tip = can ? normal : blocked;
		b->setToolTip(tip);
		b->setAccessibleName(tip);
	};
	apply(btnAddScene_, QString::fromUtf8(obs_module_text("SceneAnchor.AddScene")));
	apply(btnAddFolder_, QString::fromUtf8(obs_module_text("SceneAnchor.AddFolder")));
}

void TreeDock::updateRemoveTooltip()
{
	const QModelIndex cur = view_->currentIndex();
	QStandardItem *it = cur.isValid() ? itemAtSourceIndex(cur) : nullptr;
	const int kind = it ? it->data(RoleKind).toInt() : -1;
	const char *key = "SceneAnchor.Remove";
	if (kind == RowPlan::Folder)
		key = "SceneAnchor.Menu.RemoveFolderTip";
	else if (kind == RowPlan::Scene)
		key = "SceneAnchor.Menu.RemoveSceneTip";
	const QString tip = QString::fromUtf8(obs_module_text(key));
	btnRemove_->setToolTip(tip);
	btnRemove_->setAccessibleName(tip);
}

QStandardItem *TreeDock::itemAtSourceIndex(const QModelIndex &proxyIdx) const
{
	return model_->itemFromIndex(proxy_->mapToSource(proxyIdx));
}

NodePath TreeDock::pathOfItem(const QStandardItem *it) const
{
	NodePath p;
	for (const QVariant &v : it->data(RolePath).toList())
		p.push_back(v.toInt());
	return p;
}

QModelIndex TreeDock::findRowIndex(const QString &key) const
{
	QStandardItem *it = items_.value(key, nullptr);
	return it ? proxy_->mapFromSource(model_->indexFromItem(it)) : QModelIndex();
}

// 自底向上摘出跨父级移动的行，再删除消失的节点。解散文件夹时，子项因此能
// 在旧父项销毁前脱离；takeRow 转移的所有权由本次投影的 insertRow 接回。
static void detachRows(QStandardItem *parent, const QHash<QStandardItem *, QStandardItem *> &destinations)
{
	for (int row = parent->rowCount() - 1; row >= 0; --row) {
		auto *item = parent->child(row);
		if (item->rowCount())
			detachRows(item, destinations);
		auto *dest = destinations.value(item);
		if (!dest)
			parent->removeRow(row);
		else if (dest != parent)
			parent->takeRow(row);
	}
}

struct Placement {
	QStandardItem *item;
	QStandardItem *parent;
	int row;
};

static std::vector<Placement> prepareRows(QStandardItem *root, const std::vector<RowPlan> &plan,
					  QHash<QString, QStandardItem *> &items)
{
	// 先确定所有新父项，再修改 Qt 树。投影为先序，同层顺序就是最终行序。
	std::vector<Placement> rows;
	rows.reserve(plan.size());
	struct Parent {
		QStandardItem *item;
		int row;
	};
	std::vector<Parent> stack{{root, 0}};
	QHash<QStandardItem *, QStandardItem *> destinations;
	QHash<QString, QStandardItem *> next;
	for (const auto &r : plan) {
		stack.resize(r.depth + 1);
		auto &parent = stack.back();
		const auto key = r.key();
		auto *item = items.value(key);
		if (!item) {
			item = new QStandardItem;
			item->setData(key, RoleKey);
		}
		next.insert(key, item);
		destinations.insert(item, parent.item);
		rows.push_back({item, parent.item, parent.row++});
		stack.push_back({item, 0});
	}
	items.swap(next);
	detachRows(root, destinations);
	return rows;
}

void TreeDock::rebuild()
{
	if (rebuilding_ || !collection_)
		return;
	rebuilding_ = true;
	if (resetRows_) {
		// 复制集合可能复用 UUID。只在新集合已就绪、Qt 已退出旧模型通知栈后丢弃旧行。
		items_.clear();
		model_->removeRows(0, model_->rowCount());
		resetRows_ = false;
		setEnabled(true);
	}

	// Task 12 fix round 1：图标按主题分色（见 anchorFolderIcon/anchorSceneIcon），
	// THEME_CHANGED 触发的这次 rebuild 必须真的换色——static 缓存会把第一次主题下的
	// 图标焊死，之后再怎么切主题都读不到新文件。改普通局部变量，每次 rebuild 现取，
	// 相比重建整个 model 这点 I/O 可以忽略。
	// fix round 3：深浅色的判定改问 view_ 的实际调色板而非 obs_frontend_is_theme_dark()
	// （原因见 anchorIcon 上方注释），行图标与工具栏按钮图标共用这同一次判定结果。
	const QColor viewBg = view_->palette().color(QPalette::Base);
	// 一行上的色会落在两种背景上：普通行的树底，和选中行的高亮条。图标是重建时烘死
	// 的，之后选不选中它不知道，所以求解时两块都要满足（见 readableOn）。
	const QColor selBg = view_->palette().color(QPalette::Highlight);
	const bool darkIcons = viewBg.lightness() < 128;
	const QIcon folderIcon = anchorFolderIcon(darkIcons);
	const QIcon sceneIcon = anchorSceneIcon(darkIcons);
	// 场景行图标默认**开**。曾经改成默认关，理由是"文件夹和场景都有图标则图标不说明任何事，
	// 关掉后有图标=文件夹才是真信号"，且 OBS 原生场景列表确实零图标。那个论证本身没错，
	// 但它输给排版：原生列表是**平铺**的，只有一种节点，无需类型区分；本插件的树在同一层
	// 同时放文件夹与场景，文件夹有图标而场景没有，文字左边缘就是参差的；再加上整行只剩
	// 文字，行高 22 逻辑像素配纯文字，密度与留白严重失衡，真机上看就是"没做完"。
	// 保留选项：想要原生那种纯文字观感的人一个右键即可关掉（本机用户在上一代插件里就是关的）。
	const bool icons = ObsBridge::get()->option(kOptIcons.key, kOptIcons.def);
	// fix round 2：工具栏的新建文件夹按钮跟树行共用同一次主题判定，不再在构造函数里
	// 单独设一次——那次是一锤子买卖，主题切换后再也不会更新，而这里每次 rebuild 都过。
	// 另两个按钮同理：构造函数里设一次会在切主题后留下错色图标。
	btnAddFolder_->setIcon(folderIcon);
	btnAddScene_->setIcon(anchorPlusIcon(darkIcons));
	btnRemove_->setIcon(anchorTrashIcon(darkIcons));
	btnSettings_->setIcon(anchorDotsIcon(darkIcons));
	// 删除键带一圈危险色描边。颜色不写死：从预设红出发，按**按钮自己画在什么上**
	// 调过对比度，明暗主题与 System 都成立（写死 #C01C37 会在浅色主题上糊成一片）。
	{
		const QColor btnBg = btnRemove_->palette().color(QPalette::Button);
		const QColor danger = readableOn(QColor("#d13438"), {btnBg, viewBg}, kMinContrast);
		btnRemove_->setStyleSheet(QStringLiteral("QToolButton { border: 1px solid %1; }").arg(danger.name()));
	}

	const QString selected = view_->currentIndex().data(RoleKey).toString();
	const int scroll = view_->verticalScrollBar()->value();

	auto *b = ObsBridge::get();
	const auto live = b->liveCanvases();
	const auto plan =
		planProjection(b->store, live, QString::fromUtf8(obs_module_text("SceneAnchor.UnfiledHeader")));
	// 行重建前先取一次当前状态：字体在构建时直接写好，避免构建完再全表扫描一遍。
	const QString prog = b->currentSceneUuid();
	const QString prev = b->currentPreviewUuid();

	const auto rows = prepareRows(model_->invisibleRootItem(), plan, items_);

	// 行高钉成「图标高与字体高的较大值 + 1」，与图标开不开无关。不钉的话关掉图标
	// 行高从 18 掉到 15（量具实测），一个纯显示开关把整棵树重排一遍，正读着的行会跳位。
	// 不用样式表写死像素：OBS 的 Appearance/FontScale 会变，这里跟着字体走。
	const int rowH = qMax(view_->iconSize().height(), QFontMetrics(view_->font()).height()) + 2;
	std::vector<QStandardItem *> folders;
	int folderRows = 0, sceneRows = 0, unfiledRows = 0;

	for (size_t i = 0; i < plan.size(); ++i) {
		const auto &r = plan[i];
		const auto [item, parent, row] = rows[i];
		item->setText(r.name);
		item->setData(int(r.kind), RoleKind);
		item->setData(r.uuid, RoleUuid);
		QVariantList pl;
		for (int part : r.path)
			pl << part;
		item->setData(pl, RolePath);
		item->setData(r.canvas, RoleCanvas);
		item->setData(r.placed, RolePlaced);
		item->setData(r.color, RoleColor); // 右键菜单读它来标出当前选中的色
		Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
		if (r.kind == RowPlan::Folder)
			f |= Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable;
		else if (r.kind == RowPlan::Scene)
			f |= Qt::ItemIsDragEnabled | Qt::ItemIsEditable;
		else
			f = Qt::ItemIsEnabled | Qt::ItemIsDropEnabled; // header：不可选，不可编辑
		item->setFlags(f);
		item->setSizeHint(QSize(0, rowH));
		if (r.kind != RowPlan::Header)
			item->setToolTip(r.name); // 窄 dock 会省略长名字，悬停时给出全名
		// 画布表头此前与场景行同字重同色，看着像可点的树项，实际不可选。用调色板的
		// 颜色标签 = 给这一行已有的图标染色（见 tintedIcon 上方的三轮取舍记录）。
		// 上色前先按实际背景调对比度：存的是原色，画的是可读的那一版。图标按图形门槛，
		// 关掉图标后同一支色是**文字**，要按正文门槛再解一次（门槛不同，见 kMinTextContrast）。
		const QColor raw(r.color);
		const QVector<QColor> rowBgs{viewBg, selBg};
		const QColor tag = raw.isValid() ? readableOn(raw, rowBgs, kMinContrast) : QColor();
		const QColor tagText = raw.isValid() ? readableOn(raw, rowBgs, kMinTextContrast) : QColor();
		// 图标开关必须**同时**管文件夹与场景，不能只管场景。QTreeView 的缩进是
		// (层级 + 根装饰) * indentation，补不回图标那一栏的宽度：只关场景图标的话，
		// 顶层场景名与顶层文件夹名会差出整整一个图标宽（真机实测 41 / 74），而文件夹
		// **内**的场景名反倒比其父文件夹名更靠左（66 / 74），层级在视觉上是反的。
		// 也试过给场景行塞等宽透明占位来对齐——对齐是对齐了，但关掉图标仍白占 24
		// 物理像素，既没图标也没省出地方，在 120 逻辑像素宽的 dock 上尤其亏。
		// 两边一起关最干净：同层共用一条左边界、子项必然比父项靠右、宽度一分不浪费。
		// 代价是空文件夹失去图标标识。拖放时不受影响：canDropMimeData 对场景返回 false，
		// 只有文件夹会出现「落入」指示框，所以拖的时候仍分得清，未做额外补偿。
		if (!icons && !item->icon().isNull())
			item->setData({}, Qt::DecorationRole);
		if (r.kind != RowPlan::Header && (icons || !tagText.isValid()) &&
		    item->data(Qt::ForegroundRole).isValid())
			item->setData({}, Qt::ForegroundRole);
		if (r.kind == RowPlan::Header) {
			// 表头不染色、不给图标：它是段落标题，不是可切换的东西。用调色板的
			// 占位色压暗一档，与 OBS 自己的分组标题同一读感。
			item->setForeground(view_->palette().color(QPalette::PlaceholderText));
		} else if (icons) {
			const QIcon &base = r.kind == RowPlan::Folder ? folderIcon : sceneIcon;
			if (!tag.isValid()) {
				if (item->icon().cacheKey() != base.cacheKey())
					item->setIcon(base);
			} else {
				// 同一 (基础图标, 标签色) 在多次 rebuild 之间复用染色结果；基础图标
				// 按文件缓存，深浅主题是不同文件、cacheKey 不同，不会串色。
				const QString key =
					QString::number(base.cacheKey()) + QLatin1Char('/') + tag.name(QColor::HexArgb);
				auto cached = tintedIcons_.constFind(key);
				if (cached == tintedIcons_.constEnd())
					cached = tintedIcons_.insert(key, tintedIcon(base, tag));
				if (item->icon().cacheKey() != cached.value().cacheKey())
					item->setIcon(cached.value());
			}
		} else if (tagText.isValid()) {
			// 没有图标可染，颜色标签落到文字上。注意：这一行被选中时，样式会用
			// HighlightedText 覆盖逐行的前景色，标签色在选中那一瞬间不显示——
			// 要保住它得把 delegate 请回来，§6b 记着那条路为什么被放弃。
			item->setForeground(tagText);
		}
		if (r.kind == RowPlan::Scene) {
			QFont font = item->font();
			font.setBold(!prog.isEmpty() && r.uuid == prog);
			font.setItalic(!prev.isEmpty() && r.uuid == prev);
			item->setFont(font);
		}
		if (parent->child(row) != item) {
			if (item->model())
				parent->takeRow(item->row());
			parent->insertRow(row, item);
		}
		if (r.kind == RowPlan::Folder) {
			++folderRows;
			folders.push_back(item);
		} else if (r.kind == RowPlan::Scene) {
			++sceneRows;
			if (!r.placed)
				++unfiledRows;
		}
	}

	obs_log(LOG_INFO, "rebuild: %d rows (%d folders, %d scenes, %d unfiled) across %zu canvas(es), mru=%d",
		(int)plan.size(), folderRows, sceneRows, unfiledRows, live.size(), (int)b->store.mru().size());

	// 文件夹有没有内容：构建完再回填。drawBranches 要用它来决定箭头的浓淡，而在绘制路径里
	// 调 QSortFilterProxyModel::rowCount() 会创建代理的内部映射——那是在 paint 期间改动模型
	// 状态，Qt 明确不建议。这里在构建期算好存进 role，绘制时只读。
	for (auto *it : folders)
		it->setData(it->rowCount() > 0, RoleHasKids);
	restoreExpansion();

	// 同一行仍在原位时不碰 selectionModel，保留多选。移动导致索引失效时按身份恢复。
	const QString target = selected.isEmpty() ? prog : selected;
	if (view_->currentIndex().data(RoleKey).toString() != target)
		view_->setCurrentIndex(findRowIndex(target));
	// 先决定提示的显隐再恢复滚动位置：反过来的话，显隐引发的重排会改变滚动条量程，
	// 刚设好的值被夹掉，用户眼里就是"建完文件夹视图跳了一下"。
	hintWanted_ = folderRows == 0;
	updateHintCap();
	updateStatus(); // 过滤中的状态行要在重建之后重算（命中项可能被外部事件删掉了） // 由它统一决定可见性（宽/高不够时整段隐藏）
	// 根层的展开箭头栏，只在**顶层确实有一个能展开的文件夹**时才占位。
	//
	// QTreeView 的缩进是 (层级 + rootIsDecorated) * indentation，是按**层**生效的：
	// 一旦打开，同层的每一行都要让出一格，包括不需要箭头的场景行。而 Qt 又只给
	// hasChildren 为真的行画箭头。两条规则叠在一起就有一个白付钱的状态：
	// 新建一个**空**文件夹——Qt 不会给它画箭头，整棵树却已经右移了一格（实测 24 物理
	// 像素 @150% DPI），为一个根本没出现的箭头买单。用户一建文件夹就看到全体右移，
	// 却找不到多出来的是什么东西。
	//
	// 曾经把判据收紧成"顶层有没有文件夹真的带着子项"，因为 Qt 不给空文件夹画箭头，
	// 那一格是白留的。现在箭头由 AnchorTreeView::drawBranches 自己画、空文件夹照样有，
	// 这一格不再白留，判据回到"顶层有没有文件夹"——也更可预期：有文件夹就有文件夹列。
	bool rootFolder = false;
	for (const auto &r : plan)
		if (r.kind == RowPlan::Folder && r.depth == 0) {
			rootFolder = true;
			break;
		}
	view_->setRootIsDecorated(rootFolder);
	view_->verticalScrollBar()->setValue(scroll);
	rebuilding_ = false;
	// 字体已在建行时按 prog/prev 写好，这里只刷新 MRU；不再走一次全表扫描。
	lastProg_ = prog;
	lastPrev_ = prev;
	refreshMru();
	updateRemoveTooltip();
	if (!pendingEditKey_.isEmpty()) {
		const QString key = std::exchange(pendingEditKey_, QString());
		QTimer::singleShot(0, collection_, [this, key] {
			const QModelIndex idx = findRowIndex(key);
			if (!idx.isValid())
				return;
			for (QModelIndex p = idx.parent(); p.isValid(); p = p.parent())
				view_->expand(p);
			view_->setCurrentIndex(idx);
			view_->selectionModel()->select(idx, QItemSelectionModel::ClearAndSelect |
								     QItemSelectionModel::Rows);
			view_->scrollTo(idx);
			view_->edit(idx);
		});
	}
}

void TreeDock::restoreExpansion()
{
	if (!collection_)
		return;
	// 等代理映射稳定后再恢复。读取最新 store，避免捕获已经删除的行或过期展开态。
	const auto generation = ++expansionGeneration_;
	QTimer::singleShot(0, collection_, [this, generation] {
		if (generation != expansionGeneration_)
			return;
		QScopedValueRollback<bool> guard(rebuilding_, true);
		if (!search_->text().isEmpty()) {
			view_->expandAll();
			return;
		}
		for (auto *item : std::as_const(items_)) {
			if (item->data(RoleKind).toInt() != RowPlan::Folder)
				continue;
			const auto *node =
				ObsBridge::get()->store.nodeAt(item->data(RoleCanvas).toString(), pathOfItem(item));
			if (node && item->data(RoleKey).toString() == node->key())
				view_->setExpanded(proxy_->mapFromSource(item->index()), node->expanded);
		}
	});
}

void TreeDock::onSceneRenamed(const QString &uuid)
{
	auto *item = items_.value(uuid);
	if (!item)
		return; // 集合已切换或场景已删除，结构变化由列表事件处理
	auto *bridge = ObsBridge::get();
	const auto name = bridge->sceneNameIfMainCanvas(uuid);
	if (name.isEmpty() || (item->text() == name && item->toolTip() == name))
		return;

	// 代理过滤可能改变当前行。显示同步不能触发改名回写或切换直播场景。
	QScopedValueRollback<bool> guard(rebuilding_, true);
	item->setText(name);
	item->setToolTip(name);
	if (!search_->text().isEmpty()) {
		view_->expandAll();
		updateStatus();
		updateRemoveTooltip();
	}
	if (bridge->store.mru().contains(uuid))
		refreshMru();
}

void TreeDock::onSceneStateChanged()
{
	auto *b = ObsBridge::get();
	applySceneHighlight(b->currentSceneUuid(), b->currentPreviewUuid());
	refreshMru();
}

void TreeDock::applySceneHighlight(const QString &prog, const QString &prev)
{
	if (prog == lastProg_ && prev == lastPrev_)
		return;
	// 字体高亮是纯显示变更，但 setFont → setData(FontRole) → dataChanged → itemChanged，
	// 而 itemChanged 处理器不按 role 过滤，会把它当成改名提交（Critical，最终整支审查发现）。
	// 这里只碰旧/新 program 与 preview 至多四行，且逐项确认字体真的变了才写。
	const bool wasRebuilding = rebuilding_;
	rebuilding_ = true;
	const QString affected[] = {lastProg_, lastPrev_, prog, prev};
	for (const QString &u : affected) {
		if (u.isEmpty())
			continue;
		QStandardItem *it = items_.value(u, nullptr);
		if (!it)
			continue;
		QFont f = it->font();
		const bool bold = !prog.isEmpty() && u == prog;
		const bool italic = !prev.isEmpty() && u == prev;
		if (f.bold() == bold && f.italic() == italic)
			continue;
		f.setBold(bold);
		f.setItalic(italic);
		it->setFont(f);
	}
	rebuilding_ = wasRebuilding;
	lastProg_ = prog;
	lastPrev_ = prev;
}

// 过滤态的一句话状态。
void TreeDock::updateStatus()
{
	updateCreateAvailability();
	const bool filtering = !search_->text().isEmpty();
	if (!filtering) {
		status_->setVisible(false);
		status_->setText(QString());
		return;
	}
	// 走视图的可见顺序而不是自己递归模型：折叠起来的文件夹里的命中项屏幕上看不见，
	// 把它算成「有结果」就会漏报无匹配（与搜索回车那处同一个理由）。文件夹本身也是结果：
	// 只匹配到一个空文件夹时树里明明有行，不能报「没有匹配」。未归类表头只是分组标题，
	// 不算结果——否则搜到表头文字时会错误地压掉 NoMatch。
	bool anyResult = false;
	for (QModelIndex i = proxy_->index(0, 0, QModelIndex()); i.isValid(); i = view_->indexBelow(i)) {
		const int kind = i.data(RoleKind).toInt();
		if (kind == RowPlan::Scene || kind == RowPlan::Folder) {
			anyResult = true;
			break;
		}
	}
	// 无匹配是第三种状态，既不是「空库」也不是「有内容」：以前它长得像插件坏了。
	// 两个键名分开写：check-locales.py 靠 grep 代码里的 obs_module_text 调用来核对引用，
	// 把键塞进三元表达式的条件里会让它误判成"定义了但没用到"。
	const QString text = anyResult ? QString::fromUtf8(obs_module_text("SceneAnchor.FilterNoDrag"))
				       : QString::fromUtf8(obs_module_text("SceneAnchor.NoMatch"));
	status_->setText(text);
	status_->setVisible(true);
}

// 提示文字的限高：见构造里 updateHintCap() 调用处的说明。
void TreeDock::updateHintCap()
{
	const int cap = qMax(48, height() / 3);
	hint_->setMaximumHeight(cap);
	// 放不下就整段不显示。截一半的引导读起来是"这里坏了"——真机上量到过
	// 「还没有文件夹 —— 用下方的 文件夹按钮新」后面整句消失。宁可不给引导：
	// 它只是新手上手的提示，不是功能，缺席无害，残缺有害。
	// 用 heightForWidth 按当前可用宽度算真实换行高度，比预估行数可靠；
	// 减 20 是 hint_ 自己的左右 contentsMargins（10+10）。
	const bool fits = hint_->heightForWidth(qMax(1, width() - 20)) <= cap;
	// 搜索时空状态提示会和“新建入口已禁用”矛盾：提示让用户点文件夹按钮，按钮却是灰的。
	// 过滤期间整段隐藏，只留状态行；清空搜索后 hintWanted_ 仍表示“没有文件夹”，提示回来。
	hint_->setVisible(hintWanted_ && search_->text().isEmpty() && fits);
}

void TreeDock::resizeEvent(QResizeEvent *e)
{
	QWidget::resizeEvent(e);
	updateHintCap();
	if (qAbs(width() - mruWidth_) > 8)
		refreshMru();
}

void TreeDock::buildSettingsMenu(QMenu &menu)
{
	auto *b = ObsBridge::get();
	QMenu *dc = menu.addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.DoubleClick")));
	const QString cur = b->doubleClickMode();
	QString curLabel;
	for (const auto &[key, label] :
	     {std::pair<QString, QString>{QStringLiteral("transition"),
					  QString::fromUtf8(obs_module_text("SceneAnchor.DC.Transition"))},
	      {QStringLiteral("rename"), QString::fromUtf8(obs_module_text("SceneAnchor.DC.Rename"))},
	      {QStringLiteral("none"), QString::fromUtf8(obs_module_text("SceneAnchor.DC.None"))}}) {
		QAction *a = dc->addAction(label);
		a->setCheckable(true);
		a->setChecked(key == cur);
		if (key == cur)
			curLabel = label;
		const QString k = key;
		connect(a, &QAction::triggered, this, [b, k] { b->setDoubleClickMode(k); });
	}
	// 把当前值带到父项上：不点开就知道现在是什么，也不必为了看一眼设置钻进子菜单。
	if (!curLabel.isEmpty())
		dc->setTitle(QStringLiteral("%1  —  %2").arg(dc->title(), curLabel));

	// 「选中即切换」与双击动作并列——两者都是"这个手势做什么"，属同一类。
	QAction *sel = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Opt.SelectSwitches")));
	sel->setCheckable(true);
	sel->setChecked(b->option(kOptSelectSwitches.key, kOptSelectSwitches.def));
	// 这项开着时方向键每过一行就真切一次直播画面——行为是有意的（对齐原生列表），
	// 但界面上此前没有任何地方说过，用户只会在切错之后才发现。
	sel->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Opt.SelectSwitchesTip")));
	connect(sel, &QAction::triggered, this, [b](bool on) { b->setOption(kOptSelectSwitches.key, on); });

	// 显示类选项单开一组：改的是画什么，不是手势做什么。两项都要 rebuild/refresh 才可见。
	QMenu *disp = menu.addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Display")));
	QAction *mru = disp->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Opt.ShowMru")));
	mru->setCheckable(true);
	mru->setChecked(b->option(kOptShowMru.key, kOptShowMru.def));
	connect(mru, &QAction::triggered, this, [this, b](bool on) {
		b->setOption(kOptShowMru.key, on);
		refreshMru();
		// 条出现/消失会把整棵树推上下移，正读着的那一行会跑出可视区；
		// 不保留占位（那是为一条已被用户关掉的功能永久扣住 24px），只把选中行带回视野。
		if (view_->currentIndex().isValid())
			view_->scrollTo(view_->currentIndex());
	});
	QAction *ico = disp->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Opt.SceneIcons")));
	ico->setCheckable(true);
	ico->setChecked(b->option(kOptIcons.key, kOptIcons.def));
	connect(ico, &QAction::triggered, this, [this, b](bool on) {
		b->setOption(kOptIcons.key, on);
		rebuild();
	});
}
