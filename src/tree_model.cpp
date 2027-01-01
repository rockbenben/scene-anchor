// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "tree_dock.h"
#include "obs_bridge.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <obs-module.h>
#include <algorithm>

static const char *kMime = "application/x-scene-anchor";

QStringList AnchorModel::mimeTypes() const
{
	return {QString::fromUtf8(kMime)};
}
Qt::DropActions AnchorModel::supportedDropActions() const
{
	return Qt::MoveAction;
}

QMimeData *AnchorModel::mimeData(const QModelIndexList &indexes) const
{
	// 拖拽结果必须按文档序而非选择序，这正是被替代插件多选拖拽出错的地方（J-3）：
	// 用户随手多选出的 QModelIndexList 顺序不保证跟树上位置一致，直接喂给 moveNodes 会错乱。
	QModelIndexList sorted = indexes;
	std::sort(sorted.begin(), sorted.end(), [](const QModelIndex &a, const QModelIndex &b) {
		QModelIndex x = a, y = b;
		std::vector<int> pa, pb;
		for (; x.isValid(); x = x.parent())
			pa.insert(pa.begin(), x.row());
		for (; y.isValid(); y = y.parent())
			pb.insert(pb.begin(), y.row());
		return pa < pb;
	});
	QJsonArray arr;
	for (const QModelIndex &idx : sorted) {
		if (idx.column() != 0)
			continue;
		QStandardItem *it = itemFromIndex(idx);
		const int kind = it->data(RoleKind).toInt();
		QJsonObject o;
		o["generation"] = QString::number(ObsBridge::get()->generation());
		o["canvas"] = it->data(RoleCanvas).toString();
		o["key"] = it->data(RoleKey).toString();
		o["placed"] = it->data(RolePlaced).toBool() || kind == RowPlan::Folder;
		o["uuid"] = it->data(RoleUuid).toString();
		QJsonArray p;
		for (const QVariant &v : it->data(RolePath).toList())
			p.append(v.toInt());
		o["path"] = p;
		arr.append(o);
	}
	auto *mime = new QMimeData();
	mime->setData(QString::fromUtf8(kMime), QJsonDocument(arr).toJson(QJsonDocument::Compact));
	return mime;
}

bool AnchorModel::canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) const
{
	if (!data->hasFormat(QString::fromUtf8(kMime)))
		return false;
	if (parent.isValid()) {
		QStandardItem *p = itemFromIndex(parent);
		const int k = p->data(RoleKind).toInt();
		if (k == RowPlan::Scene)
			return false; // 场景不是容器
		// 目标 canvas 必须与所有源一致——跨 canvas 移动无安全语义（canDropMimeData 层的第一道拒绝）
		const auto arr = QJsonDocument::fromJson(data->data(QString::fromUtf8(kMime))).array();
		for (const auto v : arr)
			if (v.toObject()["canvas"].toString() != p->data(RoleCanvas).toString())
				return false;
	}
	return true;
}

bool AnchorModel::dropMimeData(const QMimeData *data, Qt::DropAction, int row, int, const QModelIndex &parent)
{
	const auto arr = QJsonDocument::fromJson(data->data(QString::fromUtf8(kMime))).array();
	if (arr.isEmpty() || ObsBridge::get()->changingCollection())
		return false;
	auto *b = ObsBridge::get();

	// 目标：folder → 其 store 路径；header/空白 → 该 canvas 根
	QString canvas;
	NodePath destFolder;
	QStandardItem *container = parent.isValid() ? itemFromIndex(parent) : nullptr;
	if (parent.isValid()) {
		canvas = container->data(RoleCanvas).toString();
		if (container->data(RoleKind).toInt() == RowPlan::Folder) {
			for (const QVariant &v : container->data(RolePath).toList())
				destFolder.push_back(v.toInt());
			const auto *dest = b->store.nodeAt(canvas, destFolder);
			if (!dest || dest->key() != container->data(RoleKey).toString())
				return false;
		}
		// header → destFolder 留空 = 根
	} else {
		// 视口空白（多 canvas 时 header 恒是顶层行，这条路径基本只有单 canvas 才可能命中）：根，
		// canvas 取拖拽项里第一个（文档序）的 canvas；跨 canvas 项下面静默丢弃（双保险，见 J-3）
		canvas = arr.first().toObject()["canvas"].toString();
	}

	// destIndex 坐标陷阱（本项目同一形状的第三个缺陷，前两个是 J-3/R-19——下一个改这里的人
	// 请先读完这段）：row 是 Qt 给的**视图行号**，落在这个 drop 容器（folder 的 model 子项，
	// 或 canvas 根）当前显示的行序里；moveNodes 的 destIndex 要的却是**store 子索引**，是
	// TreeNode::children 数组里的位置。这两套坐标只在"每个 store 子节点都恰好产生一行"时
	// 才重合。removeSceneWithUndo 故意把删除场景的僵尸节点留在 store 里等 Ctrl+Z，
	// SCENE_LIST_CHANGED 又不触发 resolveAndPrune 去清掉它，walkChildren 对活不下去的 uuid
	// 不产行——store 子数组因此能出现"没有对应行"的空洞，单纯数行号数出来的位置会比真实
	// store 索引偏小（复现：文件夹 [S1,S2,S3]，删 S2 留僵尸，视图只剩 [S1,S3] 两行，原先
	// "数行号"的算法会把"拖到底部"算成 store 索引 2——正好卡在 S3 前面，插入点相对 S3
	// 抵消掉，肉眼看不出任何移动）。
	// 改法：直接读目标行自身的 RolePath 末位当 store 索引，不再数行。目标行落在根部未归类
	// 尾区（不是 Folder 也不是 RolePlaced）时视同没有目标行，退回"最后一个已放置子项的
	// store 索引 + 1"（等价于 append）；容器里没有任何已放置子项时退回 0。moveNodes/
	// placeScene 内部仍会对这个值做既有的 clamp，这里不用重复夹一遍。
	auto containerRowCount = [&] {
		return container ? container->rowCount() : rowCount();
	};
	auto containerChild = [&](int i) {
		return container ? container->child(i) : item(i);
	};
	auto isPlacedRow = [](QStandardItem *c) {
		return c->data(RoleKind).toInt() == RowPlan::Folder || c->data(RolePlaced).toBool();
	};
	const int rowCnt = containerRowCount();
	int destIndex;
	if (row >= 0 && row < rowCnt && isPlacedRow(containerChild(row))) {
		const QVariantList pl = containerChild(row)->data(RolePath).toList();
		destIndex = pl.isEmpty() ? 0 : pl.last().toInt();
	} else {
		int lastPlaced = -1;
		for (int i = 0; i < rowCnt; ++i)
			if (isPlacedRow(containerChild(i)))
				lastPlaced = i;
		destIndex = (lastPlaced < 0) ? 0
					     : containerChild(lastPlaced)->data(RolePath).toList().last().toInt() + 1;
	}

	b->applyTreeOp(obs_module_text("SceneAnchor.Undo.Move"), [&]() {
		bool any = false;
		std::vector<NodePath> paths;
		std::vector<QString> unplaced;
		for (const auto v : arr) {
			const QJsonObject o = v.toObject();
			if (o["generation"].toString() != QString::number(b->generation()))
				return false;
			if (o["canvas"].toString() != canvas)
				continue; // 跨 canvas 项静默丢弃
			if (o["placed"].toBool()) {
				NodePath p;
				for (const auto pv : o["path"].toArray())
					p.push_back(pv.toInt());
				// QDrag 的嵌套事件循环里可能发生撤销或重排，旧路径不能代表原对象。
				const auto *source = b->store.nodeAt(canvas, p);
				if (!source || source->key() != o["key"].toString())
					return false;
				paths.push_back(std::move(p));
			} else {
				const QString uuid = o["uuid"].toString();
				if (b->store.findScene(canvas, uuid) || b->sceneNameIfMainCanvas(uuid).isEmpty())
					return false;
				unplaced.push_back(uuid);
			}
		}
		// 已放置项与未归类项必须串接在同一个插入点上。moveNodes 会自行下调插入点（同父且在
		// 目标之前的项被移走），祖先吞并也会减少实际移动数——拿原始 destIndex + paths.size()
		// 推算会错位（反例：F=[A,B]，多选 F 内的 A 与未归类 S 拖到"B 之前"，S 会落到 B 之后，R-19）。
		int base = destIndex, moved = 0;
		if (!paths.empty()) {
			if (!b->store.moveNodes(canvas, paths, destFolder, destIndex, &base, &moved))
				return false; // 无效落点取消整次拖拽，不能只移动未归类项
			any = true;
		}
		int off = moved;
		for (const QString &u : unplaced)
			any |= b->store.placeScene(canvas, u, destFolder, base + off++);
		return any;
	});
	return false; // 不让 Qt 自己动行——applyTreeOp 已排队同步模型，二者打架（J-3）
}
