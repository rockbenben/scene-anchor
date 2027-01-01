// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

// 实时路径基准：600 个场景、空树（全部未归类），量 TreeDock::rebuild() 与
// 场景切换高亮的平均耗时。不进 ctest；跑法见 README 的 Build 段。

#include "fake_obs.h"
#include "obs_bridge.h"
#include "tree_dock.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMetaMethod>
#include <QTreeView>
#include <cstdio>

static void process()
{
	QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

// 同一份量具可以在改造前后编译。计时从 bridge 的通知开始，包含排队、视图更新和延迟销毁。
static int benchRename(TreeDock &dock, int k, bool trace)
{
	auto *bridge = ObsBridge::get();
	const auto *meta = bridge->metaObject();
	const int signalIndex = meta->indexOfSignal("sceneRenamed(QString)");
	const bool patch = signalIndex >= 0;
	const auto signal = meta->method(patch ? signalIndex : meta->indexOfSignal("needsRebuild()"));
	auto *view = dock.findChild<QTreeView *>();
	auto *model = dock.findChild<AnchorModel *>();
	if (!signal.isValid() || !view || !model)
		return 1;
	auto *proxy = view->model();
	auto &scene = g_scenes[static_cast<size_t>(k)];
	const auto current = view->currentIndex().data(RoleUuid);
	const int row = k + 1; // 未归类表头占第一行
	const bool visible = view->viewport()->rect().intersects(view->visualRect(proxy->index(row, 0)));

	int added = 0, removed = 0, changed = 0;
	QObject counters;
	if (trace) {
		QObject::connect(model, &QAbstractItemModel::rowsInserted, &counters,
				 [&](const QModelIndex &, int a, int b) { added += b - a + 1; });
		QObject::connect(model, &QAbstractItemModel::rowsRemoved, &counters,
				 [&](const QModelIndex &, int a, int b) { removed += b - a + 1; });
		QObject::connect(model, &QAbstractItemModel::dataChanged, &counters, [&] { ++changed; });
	}

	constexpr int runs = 37;
	qint64 total = 0;
	QElapsedTimer timer;
	for (int i = -3; i < runs; ++i) {
		g_log.clear();
		scene.name = QString("Renamed %1").arg(i);
		timer.start();
		const bool sent = patch ? signal.invoke(bridge, Qt::DirectConnection, Q_ARG(QString, scene.uuid))
					: signal.invoke(bridge, Qt::DirectConnection);
		process();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		process();
		if (i >= 0)
			total += timer.nsecsElapsed();

		const auto idx = proxy->index(row, 0);
		if (!sent || idx.data() != scene.name || idx.data(Qt::ToolTipRole) != scene.name ||
		    idx.data(RoleUuid) != scene.uuid || view->currentIndex().data(RoleUuid) != current ||
		    proxy->rowCount() != int(g_scenes.size()) + 1) {
			std::fprintf(stderr, "rename verification failed at iteration %d\n", i);
			return 1;
		}
		for (const auto &msg : g_log) {
			if (!msg.startsWith("rebuild:") && !msg.startsWith("refreshMru:")) {
				std::fprintf(stderr, "unexpected OBS action: %s\n", qPrintable(msg));
				return 1;
			}
		}
	}
	std::printf("n=%zu k=%d visible=%d patch=%d us=%.3f", g_scenes.size(), k, visible, patch,
		    double(total) / runs / 1000);
	if (trace)
		std::printf(" add=%d del=%d chg=%d", added, removed, changed);
	std::puts(" OK");
	return 0;
}

int main(int argc, char **argv)
{
	qputenv("QT_QPA_PLATFORM", "minimal");
	qputenv("QT_PLUGIN_PATH", SA_QT_PLUGIN_PATH);
	QApplication app(argc, argv);

	const auto args = app.arguments();
	const bool rename = args.value(1) == "--rename";
	const int count = rename ? args.value(2).toInt() : 600;
	bool validIndex = false;
	const int target = args.value(3).toInt(&validIndex);
	const bool trace = args.size() == 5 && args.at(4) == "--trace";
	if (rename && (count < 5 || !validIndex || target < 0 || target >= count || (args.size() != 4 && !trace))) {
		std::fprintf(stderr, "usage: bench_dock --rename <scenes >= 5> <zero-based index> [--trace]\n");
		return 2;
	}

	g_canvas = "canvas-main";
	g_program = "s0";
	g_preview.clear();
	g_icons = qgetenv("BENCH_NO_ICONS").isEmpty();
	g_mru = qgetenv("BENCH_NO_MRU").isEmpty();
	g_selectSwitches = true;
	g_dclickMode = "transition";
	for (int i = 0; i < count; ++i)
		g_scenes.push_back({QString("s%1").arg(i), QString("Scene %1").arg(i + 1)});

	auto *bridge = ObsBridge::get();
	for (int i = 0; i < 5; ++i)
		bridge->store.touchMru(g_scenes[static_cast<size_t>(i)].uuid, 5);

	TreeDock dock;
	dock.resize(460, 600);
	dock.show();
	process();
	dock.rebuild();
	process();
	if (rename)
		return benchRename(dock, target, trace);

	QElapsedTimer timer;
	constexpr int kRebuilds = 20;
	timer.start();
	for (int i = 0; i < kRebuilds; ++i) {
		dock.rebuild();
		process();
	}
	const qreal rebuildMs = double(timer.nsecsElapsed()) / 1e6 / kRebuilds;

	constexpr int kSwitches = 200;
	timer.restart();
	for (int i = 0; i < kSwitches; ++i) {
		g_program = g_scenes[static_cast<size_t>(i % g_scenes.size())].uuid;
		emit bridge->sceneStateChanged();
		process();
	}
	const qreal switchMs = double(timer.nsecsElapsed()) / 1e6 / kSwitches;

	std::printf("bench_dock: scenes=%zu rebuild=%.2f ms switch=%.2f ms\n", g_scenes.size(), rebuildMs, switchMs);
	return 0;
}
