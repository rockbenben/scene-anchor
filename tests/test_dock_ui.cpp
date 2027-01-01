// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

// 最小 UI 回归：用 fake_obs 装真的 TreeDock，离屏跑搜索状态、提示显隐、
// 新建入口禁用和“点击当前场景不重复切换”。不替代手动发布清单。

#include "fake_obs.h"
#include "obs_bridge.h"
#include "tree_dock.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMenu>
#include <QModelIndex>
#include <QPointer>
#include <QRandomGenerator>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStyleHints>
#include <QSpinBox>
#include <QThread>
#include <QToolButton>
#include <QTreeView>
#include <algorithm>
#include <cstdio>
#include <obs-module.h>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)

static QLabel *labelWithText(TreeDock &dock, const char *key)
{
	const QString text = QString::fromUtf8(obs_module_text(key));
	for (QLabel *l : dock.findChildren<QLabel *>())
		if (l->text() == text)
			return l;
	return nullptr;
}

static QToolButton *buttonWithTooltip(TreeDock &dock, const char *key)
{
	const QString text = QString::fromUtf8(obs_module_text(key));
	for (QToolButton *b : dock.findChildren<QToolButton *>())
		if (b->toolTip() == text)
			return b;
	return nullptr;
}

static QModelIndex findRow(QTreeView *view, const QString &name)
{
	for (QModelIndex i = view->model()->index(0, 0); i.isValid(); i = view->indexBelow(i))
		if (i.data(Qt::DisplayRole).toString() == name)
			return i;
	return {};
}

// 对每一步用完整投影校对 Qt 模型，覆盖重排、跨父级移动、解散、快照恢复和未归类区。
static bool matchesProjection(QStandardItem *parent, const std::vector<RowPlan> &plan, size_t &pos, int depth)
{
	for (int i = 0; i < parent->rowCount(); ++i) {
		if (pos >= plan.size())
			return false;
		const auto &r = plan[pos++];
		auto *item = parent->child(i);
		QVariantList path;
		for (int part : r.path)
			path << part;
		if (r.depth != depth || item->text() != r.name || item->data(RoleKind).toInt() != r.kind ||
		    item->data(RoleUuid).toString() != r.uuid || item->data(RolePath).toList() != path ||
		    item->data(RoleCanvas).toString() != r.canvas || item->data(RoleColor).toString() != r.color ||
		    item->data(RolePlaced).toBool() != r.placed ||
		    item->data(RoleHasKids).toBool() != (item->rowCount() > 0) ||
		    (r.kind != RowPlan::Header && item->toolTip() != r.name) ||
		    !matchesProjection(item, plan, pos, depth + 1))
			return false;
	}
	return true;
}

static void checkDrag(TreeDock &dock, AnchorModel &model)
{
	auto &store = ObsBridge::get()->store;
	store.clear();
	CHECK(store.insertFolder(g_canvas, {}, 0, "From"));
	CHECK(store.insertFolder(g_canvas, {}, 1, "To"));
	CHECK(store.placeScene(g_canvas, "s1", {0}, 0));
	CHECK(store.placeScene(g_canvas, "s2", {0}, 1));
	dock.rebuild();
	const QString before = store.toJson();
	auto *from = model.item(0);
	std::unique_ptr<QMimeData> drag(model.mimeData({from->child(1)->index(), from->child(0)->index()}));
	model.dropMimeData(drag.get(), Qt::MoveAction, -1, 0, model.index(1, 0));
	QCoreApplication::processEvents();
	const QString after = store.toJson();
	CHECK(model.item(0)->rowCount() == 0);
	CHECK(model.item(1)->rowCount() == 2);
	CHECK(store.findScene(g_canvas, "s1") == NodePath({1, 0}));
	CHECK(store.findScene(g_canvas, "s2") == NodePath({1, 1}));
	CHECK(store.fromJson(before));
	dock.rebuild();
	CHECK(model.item(0)->rowCount() == 2 && model.item(1)->rowCount() == 0);
	CHECK(store.fromJson(after));
	dock.rebuild();
	CHECK(model.item(0)->rowCount() == 0 && model.item(1)->rowCount() == 2);

	// 目标在选中的文件夹内时，整个多选拖拽都应取消，不能只移动未归类项。
	std::unique_ptr<QMimeData> mixed(model.mimeData({model.index(1, 0), model.index(3, 0)}));
	model.dropMimeData(mixed.get(), Qt::MoveAction, -1, 0, model.index(1, 0));
	CHECK(store.toJson() == after);

	// 拖拽中撤销或重排，原路径已经指向另一个文件夹，不能把替身拖走。
	std::unique_ptr<QMimeData> stale(model.mimeData({model.index(0, 0)}));
	CHECK(store.moveNodes(g_canvas, {{0}}, {}, 2));
	dock.rebuild();
	const QString reordered = store.toJson();
	model.dropMimeData(stale.get(), Qt::MoveAction, -1, 0, {});
	CHECK(store.toJson() == reordered);

	// 撤销后重新载入的同名同位置文件夹也必须拒绝旧拖拽。
	std::unique_ptr<QMimeData> previous(model.mimeData({model.index(0, 0)}));
	CHECK(store.fromJson(reordered));
	dock.rebuild();
	model.dropMimeData(previous.get(), Qt::MoveAction, -1, 0, {});
	CHECK(store.toJson() == reordered);

	// 合法混合多选仍按文档序落入空文件夹。
	std::unique_ptr<QMimeData> valid(model.mimeData({model.index(3, 0), model.item(0)->child(0)->index()}));
	model.dropMimeData(valid.get(), Qt::MoveAction, -1, 0, model.index(1, 0));
	QCoreApplication::processEvents();
	CHECK(store.findScene(g_canvas, "s1") == NodePath({1, 0}));
	CHECK(store.findScene(g_canvas, "s3") == NodePath({1, 1}));

	// 把含子项的文件夹拖进兄弟节点，再按 OBS 使用的 JSON 快照顺序撤销、重做。
	const auto nestedBefore = store.toJson();
	std::unique_ptr<QMimeData> folder(model.mimeData({model.index(1, 0)}));
	model.dropMimeData(folder.get(), Qt::MoveAction, 0, 0, model.index(0, 0));
	QCoreApplication::processEvents();
	const auto nestedAfter = store.toJson();
	CHECK(nestedBefore != nestedAfter);
	CHECK(store.findScene(g_canvas, "s3") == NodePath({0, 0, 1}));
	for (const auto &snapshot : {nestedBefore, nestedAfter}) {
		CHECK(store.fromJson(snapshot));
		emit ObsBridge::get() -> needsRebuild();
		QCoreApplication::processEvents();
		CHECK(store.toJson() == snapshot);
		const auto plan = planProjection(store, ObsBridge::get()->liveCanvases(),
						 QString::fromUtf8(obs_module_text("SceneAnchor.UnfiledHeader")));
		size_t pos = 0;
		CHECK(matchesProjection(model.invisibleRootItem(), plan, pos, 0) && pos == plan.size());
	}
}

static void replay(TreeDock &dock, AnchorModel &model, int seed, int steps)
{
	auto *bridge = ObsBridge::get();
	auto &store = bridge->store;
	store.clear();
	QRandomGenerator rng(seed);
	QString snapshot = store.toJson();
	const QString header = QString::fromUtf8(obs_module_text("SceneAnchor.UnfiledHeader"));
	for (int step = 0; step < steps; ++step) {
		std::vector<NodePath> folders{{}}, placed;
		for (const auto &row : planProjection(store, bridge->liveCanvases())) {
			if (row.kind == RowPlan::Folder)
				folders.push_back(row.path);
			if (!row.path.empty())
				placed.push_back(row.path);
		}
		const auto &dest = folders[rng.bounded(int(folders.size()))];
		const auto &scene = g_scenes[rng.bounded(int(g_scenes.size()))];
		const int index = rng.bounded(6);
		const int op = rng.bounded(10);
		if (placed.empty() || (op == 0 && folders.size() < 10))
			store.insertFolder(g_canvas, dest, index, "Same");
		else if (op == 1)
			store.placeScene(g_canvas, scene.uuid, dest, index);
		else if (op == 2) {
			const auto current = store.toJson();
			store.fromJson(snapshot);
			snapshot = current;
		} else if (op == 3)
			std::reverse(g_scenes.begin(), g_scenes.end());
		else {
			const auto &path = placed[rng.bounded(int(placed.size()))];
			switch (op) {
			case 4:
				store.removeNode(g_canvas, path);
				break;
			case 5:
				store.dissolveFolder(g_canvas, path);
				break;
			case 6:
				store.setColor(g_canvas, path, index % 2 ? "#ff2255" : "");
				break;
			case 7:
				store.renameFolder(g_canvas, path, QString::number(step));
				break;
			default:
				store.moveNodes(g_canvas, {path}, dest, index);
				break;
			}
		}
		const auto json = store.toJson();
		const auto plan = planProjection(store, bridge->liveCanvases(), header);
		g_log.clear();
		dock.rebuild();
		QCoreApplication::processEvents();
		size_t pos = 0;
		if (!matchesProjection(model.invisibleRootItem(), plan, pos, 0) || pos != plan.size() ||
		    json != store.toJson()) {
			std::fprintf(stderr, "projection mismatch seed=%d step=%d\n", seed, step);
			++failures;
			return;
		}
	}
}

// QMenu::exec 允许 OBS 在动作触发前修改集合。检查真正的菜单回调，而非直接调用 store。
static void testMenus(TreeDock &dock, QTreeView *view)
{
	auto *bridge = ObsBridge::get();
	auto &store = bridge->store;
	store.clear();
	CHECK(store.insertFolder(g_canvas, {}, 0, "Target"));
	auto trigger = [&](const QString &row, const char *key, auto duringMenu) {
		dock.rebuild();
		QCoreApplication::processEvents();
		const auto idx = findRow(view, row);
		CHECK(idx.isValid());
		bool invoked = false;
		bool checked = false;
		QTimer::singleShot(0, &dock, [&] {
			auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
			if (!menu)
				return;
			for (auto *action : menu->findChildren<QAction *>()) {
				if (action->text() != QString::fromUtf8(obs_module_text(key)))
					continue;
				checked = action->isChecked();
				duringMenu();
				action->trigger();
				invoked = true;
				break;
			}
			menu->close();
		});
		view->customContextMenuRequested(view->visualRect(idx).center());
		CHECK(invoked);
		QCoreApplication::processEvents();
		return checked;
	};
	trigger("Target", "SceneAnchor.Menu.RemoveFolder", [&] {
		CHECK(store.removeNode(g_canvas, {0}));
		CHECK(store.insertFolder(g_canvas, {}, 0, "Replacement"));
		dock.rebuild();
	});
	CHECK(store.nodeAt(g_canvas, {0}) && store.nodeAt(g_canvas, {0})->name == "Replacement");
	g_log.clear();
	trigger("Alpha", "SceneAnchor.Menu.WindowProjector", [&] {
		g_scenes.back().name = "Changed";
		emit bridge->sceneRenamed("s1");
	});
	CHECK(g_log.filter("name=Changed").size() == 1);
	g_scenes.back().name = "Alpha";
	// 每次重开菜单都要从 OBS 读回上一次设置，不能只检查 QAction 自身的勾选。
	CHECK(trigger("Alpha", "SceneAnchor.Menu.ShowInMultiview", [] {}));
	CHECK(!trigger("Alpha", "SceneAnchor.Menu.ShowInMultiview", [] {}));
	const auto removed = g_scenes.back();
	CHECK(trigger("Alpha", "SceneAnchor.Menu.ShowInMultiview", [] { g_scenes.pop_back(); }));
	g_scenes.push_back(removed);
	CHECK(trigger("Alpha", "SceneAnchor.Menu.ShowInMultiview", [] {}));
	CHECK(!trigger("Alpha", "SceneAnchor.Menu.ShowInMultiview", [] {}));
	CHECK(!trigger("Alpha", "Fade", [] {
		auto *duration = QApplication::activePopupWidget()->findChild<QSpinBox *>();
		CHECK(duration && duration->value() == 300);
		if (duration)
			duration->setValue(750);
	}));
	CHECK(trigger("Alpha", "Fade", [] {
		auto *duration = QApplication::activePopupWidget()->findChild<QSpinBox *>();
		CHECK(duration && duration->value() == 750);
	}));
	CHECK(!trigger("Alpha", "SceneAnchor.Menu.NoOverride", [] {}));
	CHECK(trigger("Alpha", "SceneAnchor.Menu.NoOverride", [] {}));
	store.clear();
	CHECK(store.insertFolder(g_canvas, {}, 0, "Original"));
	trigger("Original", "SceneAnchor.Color.Red", [&] {
		CHECK(store.insertFolder(g_canvas, {}, 0, "Sibling"));
		dock.rebuild();
	});
	CHECK(store.nodeAt(g_canvas, {0})->color.isEmpty());
	CHECK(store.nodeAt(g_canvas, {1})->color == "#d13438");
	trigger("Original", "SceneAnchor.Menu.Dissolve", [] {});
	CHECK(store.nodeAt(g_canvas, {0})->name == "Sibling" && !store.nodeAt(g_canvas, {1}));
	trigger("Sibling", "SceneAnchor.Menu.RemoveFolder", [] {});
	CHECK(!store.nodeAt(g_canvas, {0}));

	// 旧菜单仍持有相同 UUID，切换集合后也不能复制新集合中的同名场景。
	const auto count = g_scenes.size();
	trigger("Alpha", "SceneAnchor.Menu.Duplicate", [&] {
		bridge->beginCollectionChange();
		bridge->finishCollectionChange();
	});
	CHECK(g_scenes.size() == count);
}

static void checkCollectionSwitch(TreeDock &dock, QTreeView *view, AnchorModel &model)
{
	auto *bridge = ObsBridge::get();
	bridge->store.clear();
	g_program = "s2";
	g_dclickMode = "transition";
	bridge->store.touchMru("s1", 5);
	dock.rebuild();
	QCoreApplication::processEvents();
	const QPersistentModelIndex old = findRow(view, "Alpha");
	CHECK(old.isValid());
	QPointer<QToolButton> chip;
	for (auto *button : dock.findChildren<QToolButton *>())
		if (button->isVisible() && button->property("uuid").toString() == "s1")
			chip = button;
	CHECK(chip);
	view->clicked(old);
	bridge->copyFilters("s1");
	std::unique_ptr<QMimeData> mime(model.mimeData({model.index(model.rowCount() - 1, 0)}));
	emit bridge->sceneRenamed("s1");
	emit bridge->needsRebuild();
	const auto generation = bridge->generation();
	bridge->beginCollectionChange();
	bridge->beginCollectionChange(); // CHANGING 和 CLEANUP 属于同一次切换
	CHECK(bridge->generation() == generation + 1);
	CHECK(!bridge->hasCopiedFilters());
	g_scenes.back().name = "Other collection";
	g_log.clear();
	QCoreApplication::processEvents();
	CHECK(!dock.isEnabled() && old.data() == "Alpha");
	CHECK(g_log.filter("rebuild:").isEmpty());
	bridge->finishCollectionChange();
	if (chip)
		chip->click(); // deleteLater 尚未销毁的旧按钮也不能切换新集合
	QCoreApplication::processEvents();
	CHECK(dock.isEnabled() && !old.isValid());
	CHECK(findRow(view, "Other collection").isValid());
	const auto before = bridge->store.toJson();
	model.dropMimeData(mime.get(), Qt::MoveAction, -1, 0, {});
	CHECK(bridge->store.toJson() == before);
	QEventLoop loop;
	QTimer::singleShot(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 100, &loop, &QEventLoop::quit);
	loop.exec();
	CHECK(g_program == "s2" && g_log.filter("switch ").isEmpty());
	g_scenes.back().name = "Alpha";
	emit bridge->sceneRenamed("s1");
	QCoreApplication::processEvents();
	CHECK(findRow(view, "Alpha").isValid());
}

int main(int argc, char **argv)
{
	const QByteArray repoMacro = SA_REPO_ROOT;
	qputenv("QT_QPA_PLATFORM", "minimal");
	qputenv("QT_PLUGIN_PATH", SA_QT_PLUGIN_PATH);
	std::fprintf(stderr, "stage app\n");
	QApplication app(argc, argv);
	std::fprintf(stderr, "stage fixture\n");

	const QString repo = QString::fromUtf8(repoMacro);
	qputenv("SA_DATA_DIR", (repo + "/data").toUtf8());
	qputenv("SA_LOCALE", (repo + "/data/locale/en-US.ini").toUtf8());

	g_scenes = {{"s1", "Alpha"}, {"s2", "Beta"}, {"s3", "Gamma"}};
	g_canvas = "canvas-main";
	g_program = "s1";
	g_preview.clear();
	g_icons = true;
	g_mru = true;
	g_selectSwitches = true;
	g_dclickMode = "transition";

	auto *bridge = ObsBridge::get();
	std::fprintf(stderr, "stage dock\n");
	TreeDock dock;
	dock.resize(460, 600);
	dock.show();
	QCoreApplication::processEvents();
	std::fprintf(stderr, "stage rebuild\n");
	dock.rebuild();
	QCoreApplication::processEvents();
	std::fprintf(stderr, "stage find\n");

	auto *search = dock.findChild<QLineEdit *>();
	auto *hint = labelWithText(dock, "SceneAnchor.EmptyHint");
	auto *addScene = buttonWithTooltip(dock, "SceneAnchor.AddScene");
	auto *addFolder = buttonWithTooltip(dock, "SceneAnchor.AddFolder");
	CHECK(search);
	CHECK(hint);
	CHECK(addScene);
	CHECK(addFolder);
	if (!search || !hint || !addScene || !addFolder)
		return 1;

	// 初始空文件夹集合：提示可见，新建可用。
	CHECK(hint->isVisible());
	CHECK(addScene->isEnabled());
	CHECK(addFolder->isEnabled());

	// 只匹配未归类表头：提示隐藏、按 NoMatch 显示、新建禁用；禁用点击不落节点。
	search->setText(QStringLiteral("Unfiled"));
	QCoreApplication::processEvents();
	std::fprintf(stderr, "stage header search\n");
	QLabel *noMatch = labelWithText(dock, "SceneAnchor.NoMatch");
	CHECK(noMatch && noMatch->isVisible());
	CHECK(!hint->isVisible());
	CHECK(!addScene->isEnabled());
	CHECK(!addFolder->isEnabled());
	const QString before = bridge->store.toJson();
	addFolder->click();
	QCoreApplication::processEvents();
	CHECK(bridge->store.toJson() == before);

	search->clear();
	QCoreApplication::processEvents();
	CHECK(hint->isVisible());
	CHECK(addScene->isEnabled());
	CHECK(addFolder->isEnabled());

	// 只匹配一个空文件夹：状态是“搜索中不能拖动或新建”，不是 NoMatch。
	CHECK(bridge->store.insertFolder(g_canvas, {}, 0, "EmptyFolder"));
	dock.rebuild();
	QCoreApplication::processEvents();
	std::fprintf(stderr, "stage folder search\n");
	search->setText(QStringLiteral("EmptyFolder"));
	QCoreApplication::processEvents();
	QLabel *filterStatus = labelWithText(dock, "SceneAnchor.FilterNoDrag");
	CHECK(filterStatus && filterStatus->isVisible());
	CHECK(!addScene->isEnabled());
	CHECK(!addFolder->isEnabled());
	search->clear();
	QCoreApplication::processEvents();
	CHECK(addScene->isEnabled());
	CHECK(addFolder->isEnabled());

	// 搜索期间的 expandAll() 不能被清空搜索的那一刻回写进 store：清空后必须回到搜索前的折叠态。
	{
		NodePath parent;
		CHECK(bridge->store.insertFolder(g_canvas, {}, 0, "Parent", &parent));
		CHECK(bridge->store.placeScene(g_canvas, "s3", parent, 0));
		CHECK(bridge->store.setExpanded(g_canvas, parent, false));
		dock.rebuild();
		QCoreApplication::processEvents();
		auto *treeView = dock.findChild<QTreeView *>();
		CHECK(treeView);
		if (treeView) {
			const QModelIndex parentRow = findRow(treeView, QStringLiteral("Parent"));
			CHECK(parentRow.isValid());
			CHECK(!treeView->isExpanded(parentRow));
			search->setText(QStringLiteral("Gamma"));
			QCoreApplication::processEvents();
			CHECK(treeView->isExpanded(parentRow));
			search->clear();
			QCoreApplication::processEvents();
			CHECK(!treeView->isExpanded(parentRow));
		}
	}

	// 切换高亮只碰旧/新两行：600 场景时全表 setFont 是 O(N) 的 dataChanged 风暴。
	auto *view = dock.findChild<QTreeView *>();
	CHECK(view);
	if (!view)
		return 1;
	{
		auto *proxy = qobject_cast<QSortFilterProxyModel *>(view->model());
		CHECK(proxy);
		if (proxy) {
			auto *src = qobject_cast<QStandardItemModel *>(proxy->sourceModel());
			CHECK(src);
			int changes = 0;
			auto conn = QObject::connect(proxy->sourceModel(), &QAbstractItemModel::dataChanged,
						     [&changes] { ++changes; });
			g_program = "s2";
			g_preview.clear();
			emit bridge->sceneStateChanged();
			QCoreApplication::processEvents();
			CHECK(changes <= 2);
			QObject::disconnect(conn);
			if (src) {
				const QModelIndex alpha = findRow(view, QStringLiteral("Alpha"));
				const QModelIndex beta = findRow(view, QStringLiteral("Beta"));
				CHECK(alpha.isValid());
				CHECK(beta.isValid());
				if (alpha.isValid() && beta.isValid()) {
					auto *alphaItem = src->itemFromIndex(proxy->mapToSource(alpha));
					auto *betaItem = src->itemFromIndex(proxy->mapToSource(beta));
					CHECK(alphaItem && !alphaItem->font().bold());
					CHECK(betaItem && betaItem->font().bold());
				}
			}
		}
	}

	// 点击当前节目场景不重复切换；点另一个场景仍切换。
	const QModelIndex alpha = findRow(view, QStringLiteral("Alpha"));
	const QModelIndex beta = findRow(view, QStringLiteral("Beta"));
	CHECK(alpha.isValid());
	CHECK(beta.isValid());
	g_program = "s1";
	g_preview.clear();
	view->clicked(alpha);
	CHECK(g_program == QStringLiteral("s1"));
	std::fprintf(stderr, "stage click alpha\n");
	view->clicked(beta);
	// 单击切换现在等一个系统双击间隔，避免吞掉双击动作。
	{
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < QGuiApplication::styleHints()->mouseDoubleClickInterval() + 100) {
			QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
			QThread::msleep(5);
		}
	}
	CHECK(g_program == QStringLiteral("s2"));
	std::fprintf(stderr, "stage click beta\n");
	// MRU 按 uuid 取名的新路径：Beta 切换后应出现在 chip 条里。
	bool mruHasBeta = false;
	for (QToolButton *button : dock.findChildren<QToolButton *>())
		if (button->accessibleName() == QStringLiteral("Beta"))
			mruHasBeta = true;
	CHECK(mruHasBeta);

	// none 模式没有双击动作要保护，单击应立即切换（不用等双击间隔）。
	g_dclickMode = "none";
	g_program = "s2";
	g_preview.clear();
	view->clicked(alpha);
	CHECK(g_program == QStringLiteral("s1"));
	g_dclickMode = "transition";

	// 外部改名只影响目标行。排队期间再次改名时，以 OBS 最终状态为准。
	auto *model = dock.findChild<AnchorModel *>();
	CHECK(model);
	if (!model)
		return 1;
	QPersistentModelIndex keep(findRow(view, "Alpha"));
	g_log.clear();
	g_scenes[1].name = "Temporary";
	emit bridge->sceneRenamed("s2");
	g_scenes[1].name = "Final";
	emit bridge->sceneRenamed("s2");
	QCoreApplication::processEvents();
	CHECK(keep.isValid());
	CHECK(findRow(view, "Final").data(Qt::ToolTipRole) == "Final");
	bool chipUpdated = false;
	for (auto *button : dock.findChildren<QToolButton *>())
		chipUpdated |= button->accessibleName() == "Final";
	CHECK(chipUpdated);
	search->setText("Needle");
	CHECK(noMatch->isVisible());
	g_scenes[2].name = "Needle";
	emit bridge->sceneRenamed("s3");
	QCoreApplication::processEvents();
	CHECK(findRow(view, "Needle").isValid());
	CHECK(labelWithText(dock, "SceneAnchor.FilterNoDrag") == filterStatus);
	g_scenes[2].name = "Gamma";
	emit bridge->sceneRenamed("s3");
	QCoreApplication::processEvents();
	CHECK(labelWithText(dock, "SceneAnchor.NoMatch") == noMatch);
	search->clear();
	QCoreApplication::processEvents();
	for (const auto &msg : g_log)
		CHECK(!msg.startsWith("switch ") && !msg.startsWith("rename "));

	// 同名文件夹交换位置时，选中必须跟着原对象，不能落在占用旧路径的行上。
	bridge->store.clear();
	CHECK(bridge->store.insertFolder(g_canvas, {}, 0, "Same"));
	CHECK(bridge->store.insertFolder(g_canvas, {}, 1, "Same"));
	dock.rebuild();
	view->setCurrentIndex(view->model()->index(0, 0));
	const auto key = view->currentIndex().data(RoleKey);
	CHECK(bridge->store.moveNodes(g_canvas, {{0}}, {}, 2));
	dock.rebuild();
	CHECK(view->currentIndex().row() == 1 && view->currentIndex().data(RoleKey) == key);
	CHECK(!bridge->store.toJson().contains(key.toString()));
	// 跨父项移动后解散，再撤销快照。没有移动的兄弟行不能被销毁。
	const QPersistentModelIndex sibling(model->index(0, 0));
	CHECK(bridge->store.placeScene(g_canvas, "s1", {1}, 0));
	CHECK(bridge->store.setColor(g_canvas, {1, 0}, "#e03232"));
	g_icons = false;
	g_log.clear();
	emit bridge->needsRebuild();
	emit bridge->needsRebuild();
	QCoreApplication::processEvents();
	CHECK(g_log.filter("rebuild:").size() == 1);
	CHECK(sibling.isValid());
	auto *child = model->item(1)->child(0);
	CHECK(child && child->data(Qt::ForegroundRole).isValid() && child->icon().isNull());
	if (!child)
		return 1;
	const auto saved = bridge->store.toJson();
	CHECK(bridge->store.dissolveFolder(g_canvas, {1}));
	CHECK(bridge->store.setColor(g_canvas, {1}, ""));
	g_icons = true;
	dock.rebuild();
	CHECK(sibling.isValid());
	CHECK(model->item(1) == child && !child->data(Qt::ForegroundRole).isValid());
	CHECK(bridge->store.fromJson(saved));
	dock.rebuild();
	CHECK(model->item(1)->child(0) == child);
	CHECK(model->item(1)->child(0) && model->item(1)->child(0)->data(RoleColor) == "#e03232");
	// 延迟改名到达前场景已删除，不能回写旧名或触发切换。
	emit bridge->sceneRenamed("s1");
	g_scenes.erase(g_scenes.begin());
	dock.rebuild();
	QCoreApplication::processEvents();
	CHECK(!findRow(view, "Alpha").isValid());
	g_scenes.push_back({"s1", "Alpha"});
	testMenus(dock, view);
	checkCollectionSwitch(dock, view, *model);

	checkDrag(dock, *model);
	const bool stress = qEnvironmentVariableIsSet("SA_STRESS");
	if (stress)
		dock.hide();
	for (int seed = 1; seed <= (stress ? 100 : 3) && !failures; ++seed)
		replay(dock, *model, seed, stress ? 1000 : 80);

	if (failures) {
		std::printf("%d FAILURES\n", failures);
		return 1;
	}
	std::printf("all ok\n");
	return 0;
}
