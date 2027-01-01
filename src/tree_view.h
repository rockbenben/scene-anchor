// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "tree_dock.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

// 自绘展开箭头。两个理由，都在真机上量过：
//
// 一、Qt 默认样式画的箭头在深色主题下几乎看不见。OBS 的主题文件里一条 QTreeView /
// ::branch 规则都没有（它自己没有 QTreeView，来源列表是 QListView 手工拼 widget），
// 于是分支指示器落到 Qt 默认实现，用 palette.dark() 上色——深色主题下量到
// rgb(27,27,27) 压 rgb(39,42,51)，对比度 1.20:1；同一行的文字是 12.68。
// 改用调色板的文字色，深浅主题自动跟随。
//
// 二、Qt 只给 hasChildren 为真的行画箭头，于是**空文件夹**没有任何标记。关掉图标后
// 它和场景行长得一模一样，分不出哪个是容器。这里按 RoleKind 画，空文件夹照样有箭头，
// 只是压低透明度表示"里面还没东西"。OBS 的空分组同样保留展开控件
// （SourceTreeItem.cpp:528），口径一致。
class AnchorTreeView : public QTreeView {
public:
	using QTreeView::QTreeView;
	bool dragging() const { return dragging_; }

protected:
	void mousePressEvent(QMouseEvent *e) override
	{
		// 上一轮拖拽的旗标留到下一次按下再清：QDrag::exec() 返回后 Qt 仍可能补发
		// clicked，若在 startDrag 返回时就清掉，松手会被当成一次普通点击。
		dragging_ = false;
		QTreeView::mousePressEvent(e);
	}
	void startDrag(Qt::DropActions actions) override
	{
		dragging_ = true;
		QTreeView::startDrag(actions); // 内部 QDrag::exec() 阻塞到拖拽结束
	}
	void drawBranches(QPainter *p, const QRect &rect, const QModelIndex &index) const override
	{
		const int ind = indentation();
		if (ind <= 0 || rect.width() < ind)
			return;
		// rect 是本行左侧的整块分支区，宽度恰好 (层级 + 根装饰) * indentation。
		// 最右一格留给本行自己的展开箭头，左边每一格对应一层祖先。
		const int cells = rect.width() / ind;
		const QColor base = palette().color(QPalette::Text);

		p->save();
		p->setRenderHint(QPainter::Antialiasing, true);

		// 缩进导引线：每层祖先在自己那一格的中线画一条竖线，贯穿整行高度，连成一列。
		// 关掉图标后深度**只能**靠缩进读，而 dock 可以窄到 120 逻辑像素、树可以嵌套多层，
		// 那时"这个场景到底属于哪个文件夹"很难扫。透明度压到 34：扫得见，不抢戏。
		// 不用 Qt 默认那套虚线连接线——它按"有没有后续兄弟"变形，在这个深度只是噪声。
		if (cells > 1) {
			QColor g = base;
			g.setAlpha(34);
			p->setPen(QPen(g, 1.0));
			for (int i = 0; i < cells - 1; ++i) {
				const qreal x = rect.left() + ind * (i + 0.5);
				p->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom() + 1));
			}
		}

		// 展开箭头：只有文件夹行有。
		if (index.data(RoleKind).toInt() == RowPlan::Folder) {
			const QRectF cell(rect.right() + 1 - ind, rect.top(), ind, rect.height());
			const bool hasKids = index.data(RoleHasKids).toBool();
			QColor c = base;
			c.setAlpha(hasKids ? 190 : 110); // 空文件夹压暗：是容器，但里面没东西
			const qreal s = ind * 0.20;      // 半臂长随缩进走，改 indentation 不用改这里
			const QPointF ctr = cell.center();
			QPainterPath path;
			if (isExpanded(index)) { // 展开：˅
				path.moveTo(ctr.x() - s, ctr.y() - s * 0.5);
				path.lineTo(ctr.x(), ctr.y() + s * 0.5);
				path.lineTo(ctr.x() + s, ctr.y() - s * 0.5);
			} else { // 折叠：›
				path.moveTo(ctr.x() - s * 0.5, ctr.y() - s);
				path.lineTo(ctr.x() + s * 0.5, ctr.y());
				path.lineTo(ctr.x() - s * 0.5, ctr.y() + s);
			}
			QPen pen(c, 1.4);
			pen.setCapStyle(Qt::RoundCap);
			pen.setJoinStyle(Qt::RoundJoin);
			p->setPen(pen);
			p->setBrush(Qt::NoBrush);
			p->drawPath(path);
		}
		p->restore();
	}

private:
	bool dragging_ = false;
};
