// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "tree_dock.h"
#include "obs_bridge.h"
#include <QHBoxLayout>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <obs-module.h>
#include <plugin-support.h>
#include <algorithm>
#include <tuple>
#include <QFontMetrics>

// MRU chip 的宽度上限。量具 tests/ux_probe.cpp 实测：不设上限时五个中文场景名的 chip
// 自然宽度合计 911px，QHBoxLayout 的最小宽度因而被顶到 915px，并原样传导成整个 dock 的
// 最小宽度——dock 无法被拖窄成侧边栏，且在任何宽度下最右侧 chip 都溢出容器（截图可见）。
// 上限 + 省略号把单个 chip 封顶，滚动区则让整条不再参与 dock 的最小宽度计算。
static constexpr int kMruChipMax = 150;
// 下限：低于此宽度 chip 读不出是哪个场景。真机上 64 太小——297 逻辑像素宽的 dock 里
// 塞下 4 个，每个只剩「自…屏」「sc…像头」这种两头各两字的残段，等于没有。
// 88 起步换来每行少一两个 chip，但每个都认得出。MRU 的价值本来也集中在最前面一两个。
static constexpr int kMruChipMin = 88;
// 省略之后**至少还要剩多少像素的名字**才算认得出。48px ≈ 10pt 下四个汉字或八个拉丁字母；
// 量具实测 dock 200 宽时第二枚 chip 是「scr…摄像头」——两头各截一点，中间一个省略号，
// 认不出是哪个场景，白占一格。宁可少画一枚，也不摆一枚读不出的。
static constexpr int kMruChipMinText = 48;
// 「⋯」溢出按钮的宽度（含间距），放不下的最近场景从这里进菜单。
static constexpr int kMruOverflowWidth = 26;

void TreeDock::refreshMru()
{
	mruWidth_ = width();
	auto *b = ObsBridge::get();
	const QStringList mru = b->store.mru();

	// 清空时只摘布局并隐藏，deleteLater 留给事件循环：本函数可能正在某个 chip 的
	// clicked 信号里被调用（点 chip → 切场景 → sceneStateChanged → 这里），
	// 同步 delete 掉信号发送者不安全。
	auto clearChips = [this] {
		for (QToolButton *chip : mruChips_) {
			mruLayout_->removeWidget(chip);
			chip->hide();
			chip->deleteLater();
		}
		mruChips_.clear();
		if (mruMore_) {
			mruLayout_->removeWidget(mruMore_);
			mruMore_->hide();
			mruMore_->deleteLater();
			mruMore_ = nullptr;
			mruMoreMenu_ = nullptr;
		}
	};

	// 关掉时直接隐藏并返回，不再枚举场景（本函数每次场景切换都会跑）。
	if (!collection_ || !b->option(kOptShowMru.key, kOptShowMru.def)) {
		clearChips();
		mruScroll_->setVisible(false);
		return;
	}

	// MRU 只有最近几个 uuid：逐个按 uuid 取名，不再为整条 MRU 枚举整棵场景列表。
	// 之前这里调 liveCanvases() + 建全场景名字表，切换耗时随场景数线性增长；
	// 现在只剩 ≤5 次 obs_get_source_by_uuid。
	QVector<QPair<QString, QString>> mruItems;
	mruItems.reserve(mru.size());
	for (const QString &u : mru) {
		const QString name = b->sceneNameIfMainCanvas(u);
		if (!name.isEmpty())
			mruItems.push_back({u, name});
	}
	const int live_ = mruItems.size();

	// chip 宽度按当前可用宽度均分，而不是恒用上限。恒用上限时五个 chip 在真机 449 逻辑像素
	// 宽的 dock 里必然溢出，滚动区就常驻一条 12px 高的横向滚动条——MRU 区域从 34px 涨到 46px，
	// 在一个 dock 里这点纵向空间不便宜。均分后常见宽度下不再出现滚动条；窄到连下限都放不下时
	// 才让它出现，那种宽度下本来也塞不进五个有名字的按钮。
	// 用 dock 自己的宽度算，不用滚动区的 viewport 宽度：refreshMru 是从 resizeEvent 里
	// 调的，那一刻 viewport 还停在上一轮的几何上（量具实测：dock 200 时 viewport 报 100），
	// 拿它当可用宽度会把「放得下」判成放不下，整条被藏掉。
	const int avail = qMax(60, width() - 8);
	// 先定「画几枚」，再让它们均分宽度——顺序不能反。先均分再看放不放得下的话，窄 dock 上
	// 五枚 chip 会各自缩到 40px 出头（真机 217 逻辑像素宽时实测缩到只剩 "自习室…" "YY开…"
	// 这种四字残段）并顶出一条横向滚动条：既读不出是哪个场景，又白吃 12px 纵向。
	// 从多到少试，取第一个「每枚省略后都还认得出」的数量；画不下的进「⋯」。
	const int maxFit = std::max(1, (avail + 2) / (kMruChipMin + 2));
	QFontMetrics fm(mruBar_->font());
	// 两轮策略，先严后宽：第一轮只接受「每一枚都放得下全名」的数量，第二轮才允许省略到
	// 还剩 kMruChipMinText 像素。少了第一轮，会出现 297 宽画两枚全名、320 宽反而画三枚
	// 省略名这种「越宽越难读」的倒挂（量具实测过）。
	auto pick = [&](bool strict) {
		for (int n = std::min(live_, maxFit); n >= 1; --n) {
			const bool needsMore = n < live_;
			const int items = n + (needsMore ? 1 : 0); // n 枚 chip，外加挤不下时的 ⋯
			const int chrome = 2 * (items - 1) + 8 + (needsMore ? kMruOverflowWidth : 0);
			const int w = std::clamp((avail - chrome) / n, kMruChipMin, kMruChipMax);
			// 夹到下限之后可能反而放不下（两枚 88 + ⋯ 就超出 200 宽的 dock）。
			// 放不下就少画一枚，而不是让这一条常驻一条横向滚动条。
			if (n * w + chrome > avail)
				continue;
			bool ok = true;
			for (int i = 0; i < n; ++i) {
				const QString &name = mruItems[i].second;
				const int full = fm.horizontalAdvance(name);
				ok = strict ? full <= w - 16
					    : fm.horizontalAdvance(fm.elidedText(name, Qt::ElideMiddle, w - 16)) >=
						      kMruChipMinText;
				if (!ok)
					break;
			}
			if (ok)
				return qMakePair(n, w);
		}
		return qMakePair(0, kMruChipMax);
	};
	int show = 0, cap = kMruChipMax;
	std::tie(show, cap) = pick(true);
	if (show == 0)
		std::tie(show, cap) = pick(false);
	// 连一枚下限宽的 chip 都塞不进（极窄 dock）时不要整条藏掉：画一枚能画多宽画多宽，
	// 剩下的进「⋯」。藏起来等于告诉用户「这个功能没了」，而这里只是暂时挤不下。
	if (show == 0 && live_ > 0) {
		show = 1;
		cap = qMax(40, avail - (live_ > 1 ? kMruOverflowWidth + 10 : 8));
	}

	const int inserted = show;
	// 条高取**不受宽度约束时**的 chip 高度，一次量好。被压窄的按钮 sizeHint 会变高
	// （量具实测窄 dock 上 36、宽 dock 上 24），拿它定条高就等于让条高跟着 dock 宽度跳——
	// 拖一下 dock，整棵树上下爬 12px。
	int chipH = 0;
	{
		QToolButton probe(mruBar_);
		probe.setAutoRaise(true);
		chipH = probe.sizeHint().height();
	}
	// 有最近场景被宽度挤掉时，给一个「⋯」把它们列全。不这么做，「放不下的」在界面上
	// 毫无交代（日志里那句 dropped for width 只有开发者看得到），而 MRU 的价值恰恰
	// 集中在最前面几个之外的中段。
	const bool needMore = inserted > 0 && inserted < live_;
	// 切换场景只改变 MRU 顺序，不必每点一次就销毁重建整条。只有 chip 数量或「⋯」
	// 是否存在变化时才重建控件，其余情况只改文字/tooltip/宽度。
	if ((int)mruChips_.size() != inserted || ((mruMore_ != nullptr) != needMore)) {
		clearChips();
		for (int i = 0; i < inserted; ++i) {
			auto *chip = new QToolButton(mruBar_);
			chip->setAutoRaise(true);
			// uuid 放在 property 里，点击时现取：同一枚 chip 会随着 MRU 顺序换代表不同场景。
			connect(chip, &QToolButton::clicked, collection_, [chip] {
				const QString u = chip->property("uuid").toString();
				if (!u.isEmpty())
					ObsBridge::get()->switchToScene(u);
			});
			mruChips_.push_back(chip);
			mruLayout_->insertWidget(i, chip);
		}
		if (needMore) {
			mruMore_ = new QToolButton(mruBar_);
			mruMore_->setAutoRaise(true);
			mruMore_->setText(QStringLiteral("⋯"));
			mruMore_->setFixedWidth(kMruOverflowWidth - 2);
			// 默认是 DelayedPopup：单击只发 clicked()，要按住才出菜单——一个没有任何
			// 动作接住的单击，看起来就是按钮坏了。
			mruMore_->setPopupMode(QToolButton::InstantPopup);
			hideMenuIndicator(mruMore_);
			mruMore_->setToolTip(QString::fromUtf8(obs_module_text("SceneAnchor.Mru.More")));
			mruMore_->setAccessibleName(mruMore_->toolTip());
			mruMoreMenu_ = new QMenu(mruMore_);
			mruMore_->setMenu(mruMoreMenu_);
			mruLayout_->insertWidget(inserted, mruMore_);
		}
	}
	// 场景名可以很长（真机上单个 chip 自然宽度达 231px）。定宽 + 省略，全名进 tooltip。
	// 省略位置取中间而非结尾：OBS 里的场景名普遍按类别加前缀（真机上就有
	// 「YY开播-去背景|加底图」与「YY开播-小头像」），从尾部截会把两枚都截成
	// 「YY开播-…」——两个按钮长得一模一样，等于没有。从中间截保住首尾，
	// 「YY开…加底图」与「YY开…小头像」仍可区分。
	// 定宽而不是设上限：上限只封顶不收底，短名字那几枚各自缩成自己的宽度，
	// 一排 chip 就排出参差的右边（量具实测同一档 dock 里 108 / 106 / 87 / 69）。
	for (int i = 0; i < inserted; ++i) {
		auto *chip = mruChips_[i];
		const QString &uuid = mruItems[i].first;
		const QString &name = mruItems[i].second;
		chip->setProperty("uuid", uuid);
		chip->setFixedWidth(cap);
		chip->setText(fm.elidedText(name, Qt::ElideMiddle, cap - 16));
		chip->setToolTip(name);
		chip->setAccessibleName(name); // 显示文本是省略过的，读屏要拿全名
		chip->setFixedHeight(chipH);
	}
	if (mruMore_) {
		mruMore_->setFixedHeight(chipH);
		mruMoreMenu_->clear();
		for (int i = inserted; i < live_; ++i) {
			const QString uuid = mruItems[i].first;
			connect(mruMoreMenu_->addAction(mruItems[i].second), &QAction::triggered, collection_,
				[uuid] { ObsBridge::get()->switchToScene(uuid); });
		}
	}
	mruScroll_->setVisible(inserted > 0);
	if (inserted > 0) {
		// 高度取 chip 自己的 sizeHint，不取 mruBar_->sizeHint()：后者在此刻布局尚未 activate，
		// 真机实测返回的是空布局的最小高度（12 逻辑像素），滚动区因此被设成 18 物理像素高，
		// 把 40 物理像素高的 chip 裁掉大半、并被下方树视图盖住（UIA 量得 scroll=18 / chip=40）。
		// chip 是本函数刚创建的，它的 sizeHint 与布局激活时机无关。
		// show 只保证"按下限放得下"；dock 窄到连一个下限宽 chip 都放不下时滚动条仍会出现，
		// 那时要额外留出它的高度，否则又被裁掉。
		// 条高 = chip 高 +（真的溢出时）横向滚动条高。溢出与否**问 Qt 要实测**，
		// 不靠自己把 margin/spacing/按钮边框一项项加回去——那样算永远差几个像素，
		// 而差错的后果是滚动条出现了却没给它留高度，chip 又被裁掉一截。
		mruLayout_->activate();
		const bool overflows = mruBar_->sizeHint().width() > mruScroll_->viewport()->width();
		const int sb = overflows ? mruScroll_->horizontalScrollBar()->sizeHint().height() : 0;
		mruScroll_->setFixedHeight(chipH + sb);
	}
	// 两个原因都会让 chip 少于 mru 条数，分开报：陈旧条目是数据问题，宽度不足是布局问题，
	// 混成一句会让下一个看日志的人误判。
	const int stale = (int)mru.size() - live_;
	const int clipped = live_ - inserted;
	if (stale > 0 || clipped > 0)
		obs_log(LOG_INFO, "refreshMru: %d/%d shown (%d stale, %d dropped for width, cap=%d, avail=%d)",
			inserted, (int)mru.size(), stale, clipped, cap, avail);
}
