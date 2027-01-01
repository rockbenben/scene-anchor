// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "tree_dock.h"
#include "obs_bridge.h"
#include "obs_compat.h"
#include "contrast.h"
#include <QColorDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QScreen>
#include <QSpinBox>
#include <QToolButton>
#include <QWidgetAction>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <climits>

// 预设色按"好看"挑（Fluent 那一组），不按"在所有背景上够对比"挑——后者解出来的是
// 一组被逼到 100% 饱和的刺眼色（#f80000 / #927900 / #da00da 之流）。可读性交给
// readableOn 在绘制时解决。
struct Preset {
	const char *hex;
	const char *key; // locale 键后缀
};
static const Preset kColors[8] = {
	{"#d13438", "Red"},  {"#ca5010", "Orange"}, {"#c19c00", "Yellow"}, {"#107c10", "Green"},
	{"#038387", "Teal"}, {"#0078d4", "Blue"},   {"#8764b8", "Purple"}, {"#881798", "Magenta"},
};

static bool presetHas(const QString &hex)
{
	for (const Preset &p : kColors)
		if (hex.compare(QString::fromUtf8(p.hex), Qt::CaseInsensitive) == 0)
			return true;
	return false;
}

// 对比度求解（readableOn / 两个门槛）在 src/contrast.{h,cpp} —— 那里能被不链 libobs 的单元测试直接调用。

// 颜色菜单的色块。当前所选那一格加一圈高对比描边——**不能靠 QAction 的勾选标记**：
// 带图标的 QAction，勾与图标抢同一列，在 OBS 的样式表下勾会被图标盖掉，结果就是
// "当前色没打勾"（用户实测报告）。同子菜单里「最近使用」「图标」能看到勾，
// 正因为它们没有图标。描边不依赖样式表行为，深浅主题都成立。
static QPixmap colorSwatch(const QColor &raw, const QVector<QColor> &bgs, const QColor &fg, bool current)
{
	QPixmap px(16, 16);
	px.fill(Qt::transparent);
	QPainter p(&px);
	p.setRenderHint(QPainter::Antialiasing, false);
	p.fillRect(QRect(1, 1, 14, 14), readableOn(raw, bgs, kMinContrast));
	if (current) {
		p.setPen(QPen(fg, 2));
		p.drawRect(QRect(1, 1, 13, 13));
	}
	p.end();
	return px;
}

// 右键菜单全集：场景 / 文件夹 / 空白区三分支。K-5：不加「属性」「交互」——原生场景右键菜单本就没有，
// 场景无属性对话框。树里只有主画布场景（副画布不进树，理由见 ObsBridge::liveCanvases），
// 因而不再有"这一项对某些场景不可用"的分支。转场覆盖和多画面设置的兼容性处理见 obs_compat.cpp。
void TreeDock::onContextMenu(const QPoint &pos)
{
	auto *b = ObsBridge::get();
	// 菜单和颜色对话框会运行嵌套事件循环。同步尚未执行时，行路径也可能已过期。
	auto folderPath = [this, b](const QString &cv, const QString &key) -> std::optional<NodePath> {
		auto *row = items_.value(key);
		if (!row)
			return {};
		auto path = pathOfItem(row);
		const auto *node = b->store.nodeAt(cv, path);
		if (!node || node->key() != key)
			return {};
		return path;
	};
	if (!collection_ || resetRows_)
		return;
	QMenu menu(this);
	connect(b, &ObsBridge::collectionChanging, &menu, &QMenu::close);
	// 菜单里好几项靠 tooltip 说明后果（删除场景可撤销、粘贴滤镜要先复制、选中即切换会真切画面、
	// 解散与删除文件夹的差别）。QMenu 默认不显示 action tooltip——只在文件夹分支打开过，
	// 场景菜单与空白区/⋯ 菜单里的说明因此一直是死的。
	menu.setToolTipsVisible(true);
	const QModelIndex pi = view_->indexAt(pos);
	QStandardItem *it = pi.isValid() ? itemAtSourceIndex(pi) : nullptr;
	const int kind = it ? it->data(RoleKind).toInt() : -1;
	const bool canCreate = search_->text().isEmpty();
	const QString createBlockedTip = QString::fromUtf8(obs_module_text("SceneAnchor.FilterNoDrag"));

	auto addColorMenu = [&](QStandardItem *target) {
		QMenu *cm = menu.addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Color")));
		const QString cv = target->data(RoleCanvas).toString();
		const QString key = target->data(RoleKey).toString();
		const QString uuid = target->data(RoleUuid).toString();
		auto apply = [folderPath, b, cv, key, uuid](const QString &color) {
			if (!uuid.isEmpty() && b->sceneNameIfMainCanvas(uuid).isEmpty())
				return;
			b->applyTreeOp(obs_module_text("SceneAnchor.Undo.Color"), [&] {
				auto path = uuid.isEmpty() ? folderPath(cv, key) : b->store.findScene(cv, uuid);
				if (!path && !uuid.isEmpty()) {
					if (!b->store.placeScene(cv, uuid, {}, INT_MAX))
						return false;
					path = b->store.findScene(cv, uuid);
				}
				return path && b->store.setColor(cv, *path, color);
			});
		};
		// 菜单项此前直接显示十六进制码（"#d13438"），对用户毫无意义；改用颜色名。
		// 色块也过一遍 readableOn，让菜单里看到的就是行上会画出来的那个色：
		// 背景取菜单自己的 Window 加上鼠标划过时那一格的 Highlight，两块都要读得出。
		const QVector<QColor> menuBgs{menu.palette().color(QPalette::Window),
					      menu.palette().color(QPalette::Highlight)};
		const QColor menuFg = menu.palette().color(QPalette::Text);
		const QString cur = target->data(RoleColor).toString();
		for (const Preset &pc : kColors) {
			QAction *a = cm->addAction(
				QString::fromUtf8(obs_module_text(QByteArray("SceneAnchor.Color.") + pc.key)));
			const bool isCur = cur.compare(QString::fromUtf8(pc.hex), Qt::CaseInsensitive) == 0;
			a->setIcon(QIcon(colorSwatch(QColor(QString::fromUtf8(pc.hex)), menuBgs, menuFg, isCur)));
			const QByteArray hex(pc.hex);
			connect(a, &QAction::triggered, collection_, [apply, hex] { apply(QString::fromUtf8(hex)); });
		}
		cm->addSeparator();
		// 自定义配色：store 里的 color 本来就是任意字符串、渲染走 QColor(QString)，
		// 所以这条只是补一个入口，没有新的存储或渲染路径。选出来的颜色同样过
		// readableOn，用户不会因为挑了个深蓝就得到一个看不见的标签。
		QAction *custom = cm->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.CustomColor")));
		if (QColor(cur).isValid() && !presetHas(cur))
			custom->setIcon(QIcon(colorSwatch(QColor(cur), menuBgs, menuFg, true)));
		connect(custom, &QAction::triggered, collection_, [this, apply, cur, b, generation = b->generation()] {
			const QColor init = QColor(cur).isValid() ? QColor(cur) : QColor(Qt::white);
			const QColor picked = QColorDialog::getColor(
				init, this, QString::fromUtf8(obs_module_text("SceneAnchor.Menu.CustomColor")));
			if (picked.isValid() && generation == b->generation())
				apply(picked.name(QColor::HexRgb));
		});
		QAction *clear = cm->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.ClearColor")));
		connect(clear, &QAction::triggered, collection_, [apply] { apply(QString()); });
	};

	if (kind == RowPlan::Scene) {
		const QString uuid = it->data(RoleUuid).toString();

		QAction *sw = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Switch")));
		connect(sw, &QAction::triggered, collection_, [b, uuid] { b->transitionToScene(uuid); });
		menu.addSeparator();
		// fix round 1 Important：改名按 uuid 在点击时重新定位行（见 findRowIndex 注释），
		// 不捕获 pi——exec() 期间树可能已被外部事件重建，pi 会失效。
		// 键盘手势此前在界面上零可见性：F2 改名实现了但没有任何地方说。用 \t 把键位
		// 排到菜单右侧那一列——**只显字不注册** QAction 快捷键：注册会抢 OBS 的全局键
		// （F2 现在是树的内建编辑触发，Esc 是只吃搜索框焦点的 WidgetShortcut）。
		QAction *ren = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Rename")) +
					      QStringLiteral("\tF2"));
		connect(ren, &QAction::triggered, collection_, [this, uuid] {
			const QModelIndex idx = findRowIndex(uuid);
			if (idx.isValid())
				view_->edit(idx);
		});
		QAction *dup = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Duplicate")));
		connect(dup, &QAction::triggered, collection_, [b, uuid] { b->duplicateScene(uuid); });
		QAction *rm = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.RemoveScene")));
		// 这是全 dock 最危险的一项，而确认框只问「确定删除吗」。后果与可逆性放在
		// tooltip 上说（不打断、第一次读、之后不再挡路），确认框本身保持一句短问句。
		rm->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.RemoveSceneTip")));
		// 确认框文案用的场景名在菜单构建时取值捕获（sceneName），不捕获 it 本身——同上理由。
		const QString sceneName = it->text();
		connect(rm, &QAction::triggered, collection_, [this, b, uuid, sceneName, generation = b->generation()] {
			if (QMessageBox::question(
				    this, QString::fromUtf8(obs_module_text("SceneAnchor.Menu.RemoveScene")),
				    QString::fromUtf8(obs_module_text("SceneAnchor.ConfirmRemove")).arg(sceneName)) ==
				    QMessageBox::Yes &&
			    generation == b->generation())
				b->removeSceneWithUndo(uuid);
		});
		menu.addSeparator();

		// 滤镜三项收进子菜单：其中「滤镜」其实是打开 OBS 的滤镜窗口，平铺在复制/粘贴
		// 旁边读起来像第三种滤镜操作；收起来还让主菜单短两行（这层菜单此前比 dock 高）。
		QMenu *fm = menu.addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Filters")));
		QAction *cf = fm->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.CopyFilters")));
		connect(cf, &QAction::triggered, collection_, [b, uuid] { b->copyFilters(uuid); });
		QAction *pf = fm->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.PasteFilters")));
		pf->setEnabled(b->hasCopiedFilters());
		// 灰掉的主键必须自己说为什么灰着，否则用户只会反复点它。
		pf->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.PasteFiltersTip")));
		connect(pf, &QAction::triggered, collection_, [b, uuid] { b->pasteFilters(uuid); });
		QAction *flt = fm->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.OpenFilters")));
		connect(flt, &QAction::triggered, collection_, [uuid] {
			obs_source_t *s = obs_get_source_by_uuid(uuid.toUtf8().constData());
			if (s) {
				obs_frontend_open_source_filters(s);
				obs_source_release(s);
			}
		});
		menu.addSeparator();

		// 画面：投影（窗口 + 各显示器）与截屏。两个投影项合成一个子菜单，主菜单再少一行。
		auto project = [b, uuid](int monitor) {
			const auto name = b->sceneNameIfMainCanvas(uuid);
			if (!name.isEmpty())
				obs_frontend_open_projector("Scene", monitor, nullptr, name.toUtf8().constData());
		};
		QMenu *pm = menu.addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Projector")));
		QAction *winProj =
			pm->addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.WindowProjector")));
		connect(winProj, &QAction::triggered, collection_, [project] { project(-1); });
		QMenu *fsProj = pm->addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.FullscreenProjector")));
		const auto screens = QGuiApplication::screens();
		for (int i = 0; i < screens.size(); ++i) {
			QScreen *sc = screens[i];
			// 名字缺失时兜底成「显示器 2」，而不是留出一个连着两个空格的空洞。
			const QString label =
				sc->name().isEmpty()
					? QStringLiteral("%1 %2").arg(
						  QString::fromUtf8(obs_module_text("SceneAnchor.Menu.DisplayN")),
						  QString::number(i + 1))
					: sc->name();
			// 报物理分辨率：geometry() 给的是逻辑像素，150% 缩放下 2560×1440 的屏
			// 会写成 1707x960（量具实测），用户拿自己那块屏的分辨率来找永远找不到。
			// 当前的 Qt 6.11 仍没有 QScreen::physicalGeometry()，按 devicePixelRatio 换算。
			const qreal dpr = sc->devicePixelRatio();
			const QSize px(int(sc->geometry().width() * dpr + 0.5),
				       int(sc->geometry().height() * dpr + 0.5));
			// 整串走 locale：冒号全/半角、括号与空格各语言习惯不同（OBS 自己的
			// Projector.Display 也是本地化的），硬编码会把中文的「：」塞进法语串里。
			QAction *a = fsProj->addAction(
				QString::fromUtf8(obs_module_text("SceneAnchor.Menu.ProjectorDisplay"))
					.arg(i + 1)
					.arg(label)
					.arg(px.width())
					.arg(px.height()));
			connect(a, &QAction::triggered, collection_, [project, i] { project(i); });
		}
		QAction *shot = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Screenshot")));
		connect(shot, &QAction::triggered, collection_, [uuid] {
			obs_source_t *s = obs_get_source_by_uuid(uuid.toUtf8().constData());
			if (s) {
				obs_frontend_take_source_screenshot(s);
				obs_source_release(s);
			}
		});
		menu.addSeparator();

		if (const auto settings = ObsCompat::sceneSettings(uuid)) {
			QMenu *tm =
				menu.addMenu(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.TransitionOverride")));
			auto addTr = [tm, uuid, cur = settings->transition, this](const QString &label,
										  const QString &value) {
				QAction *a = tm->addAction(label);
				a->setCheckable(true);
				a->setChecked(value == cur);
				connect(a, &QAction::triggered, collection_,
					[uuid, value] { ObsCompat::setTransition(uuid, value); });
			};
			addTr(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.NoOverride")), QString());
			struct obs_frontend_source_list tl = {};
			obs_frontend_get_transitions(&tl);
			for (size_t i = 0; i < tl.sources.num; i++) {
				const QString n = QString::fromUtf8(obs_source_get_name(tl.sources.array[i]));
				addTr(n, n);
			}
			obs_frontend_source_list_free(&tl);
			auto *spin = new QSpinBox(tm);
			spin->setRange(50, 20000);
			spin->setSingleStep(50);
			spin->setSuffix(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.DurationSuffix")));
			spin->setValue(settings->durationMs);
			connect(spin, &QSpinBox::valueChanged, collection_,
				[uuid](int ms) { ObsCompat::setDuration(uuid, ms); });
			auto *wa = new QWidgetAction(tm);
			// 裸数字框没人知道它是干什么的（实测这一项的文本是空串）。
			// 包一层「标签 + 框」，标签走 locale。
			auto *durRow = new QWidget(tm);
			auto *dl = new QHBoxLayout(durRow);
			dl->setContentsMargins(8, 2, 8, 2);
			dl->setSpacing(8);
			dl->addWidget(new QLabel(
				QString::fromUtf8(obs_module_text("SceneAnchor.Menu.TransitionDuration")), durRow));
			dl->addStretch();
			dl->addWidget(spin);
			wa->setDefaultWidget(durRow);
			tm->addSeparator();
			tm->addAction(wa);

			// 多画面显隐（README 声明：多画面开着时延迟生效，无公开刷新入口）
			QAction *mv =
				menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.ShowInMultiview")));
			mv->setCheckable(true);
			mv->setChecked(settings->showInMultiview);
			connect(mv, &QAction::triggered, collection_,
				[uuid](bool on) { ObsCompat::setShowInMultiview(uuid, on); });
		}
		menu.addSeparator();
		addColorMenu(it);
	} else if (kind == RowPlan::Folder) {
		const QString cv = it->data(RoleCanvas).toString();
		auto currentPath = [folderPath, cv, key = it->data(RoleKey).toString()] {
			return folderPath(cv, key);
		};
		QAction *addSub = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.AddSubfolder")));
		addSub->setEnabled(canCreate);
		if (!canCreate)
			addSub->setToolTip(createBlockedTip);
		connect(addSub, &QAction::triggered, collection_, [this, cv, currentPath] {
			if (auto p = currentPath())
				addFolder(cv, *p, INT_MAX);
		});
		// 底部 ＋ 按钮在选中文件夹时就是「建到这个文件夹里」，菜单里却没有这条路——
		// 同一能力两套入口形状，鼠标用户从菜单进不来。补上，走同一个 createSceneInFolder。
		QAction *addSc = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.AddSceneHere")));
		addSc->setEnabled(canCreate);
		if (!canCreate)
			addSc->setToolTip(createBlockedTip);
		connect(addSc, &QAction::triggered, collection_, [this, b, cv, currentPath] {
			if (auto p = currentPath(); p && search_->text().isEmpty())
				b->createSceneInFolder(cv, *p);
		});
		// fix round 1 Important：同场景分支，不捕获 pi，按文件夹身份在点击时重新定位。
		// 键盘手势此前在界面上零可见性：F2 改名实现了但没有任何地方说。用 \t 把键位
		// 排到菜单右侧那一列——**只显字不注册** QAction 快捷键：注册会抢 OBS 的全局键
		// （F2 现在是树的内建编辑触发，Esc 是只吃搜索框焦点的 WidgetShortcut）。
		QAction *ren = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Rename")) +
					      QStringLiteral("\tF2"));
		connect(ren, &QAction::triggered, collection_, [this, key = it->data(RoleKey).toString()] {
			const QModelIndex idx = findRowIndex(key);
			if (idx.isValid())
				view_->edit(idx);
		});
		// 「解散」与「删除」在最常见的情形（顶层文件夹只装场景）下结果看着一样，
		// 差别要到有嵌套子文件夹时才显现。菜单项本身说不清，挂 tooltip 说明后果。
		QAction *diss = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.Dissolve")));
		diss->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.DissolveTip")));
		connect(diss, &QAction::triggered, collection_, [b, cv, currentPath] {
			if (auto p = currentPath())
				b->applyTreeOp(obs_module_text("SceneAnchor.Undo.Dissolve"),
					       [&] { return b->store.dissolveFolder(cv, *p); });
		});
		QAction *rm = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.RemoveFolder")));
		rm->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Menu.RemoveFolderTip")));
		connect(rm, &QAction::triggered, collection_, [b, cv, currentPath] {
			if (auto p = currentPath())
				b->applyTreeOp(obs_module_text("SceneAnchor.Undo.RemoveFolder"),
					       [&] { return b->store.removeNode(cv, *p); });
		});
		menu.addSeparator();
		addColorMenu(it);
	} else {
		// 空白区
		QAction *addF = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.AddFolder")));
		addF->setEnabled(canCreate);
		if (!canCreate)
			addF->setToolTip(createBlockedTip);
		connect(addF, &QAction::triggered, collection_, [this] { btnAddFolder_->click(); });
		QAction *addS = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.AddScene")));
		addS->setEnabled(canCreate);
		if (!canCreate)
			addS->setToolTip(createBlockedTip);
		connect(addS, &QAction::triggered, collection_, [this] { btnAddScene_->click(); });
		menu.addSeparator();
		buildSettingsMenu(menu);
	}
	menu.exec(view_->viewport()->mapToGlobal(pos));
}

// 三个「这个 dock 怎么用」的开关。空白区右键菜单和底部 ⋯ 按钮共用这一份构造：
// 开关此前只有右键一个入口，而那个入口在界面上没有任何线索，等于没有。
