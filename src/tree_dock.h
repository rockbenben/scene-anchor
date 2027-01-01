// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "projection.h"
#include <QHash>
#include <QIcon>
#include <QStandardItemModel>
#include <QTimer>
#include <QTreeView>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMenu;
class QSortFilterProxyModel;
class QHBoxLayout;
class QScrollArea;
class QToolButton;
class QMimeData;

enum AnchorRoles {
	RoleKind = Qt::UserRole + 1, // int(RowPlan::Kind)
	RoleKey,                     // RowPlan::key()，位置改变时不变
	RoleUuid,                    // QString
	RolePath,                    // QVariantList<int>
	RoleCanvas,                  // QString
	RolePlaced,                  // bool
	RoleColor,                   // QString "#rrggbb"，用于给该行的图标染色
	RoleHasKids,                 // bool，仅 Folder 行：里面有没有内容。构建期算好，
				     // 因为 drawBranches 需要它，而在绘制路径里查模型不安全（见 .cpp）
};

class AnchorModel : public QStandardItemModel {
	Q_OBJECT
public:
	using QStandardItemModel::QStandardItemModel;
	// mime 格式 application/x-scene-anchor：JSON 数组 [{"canvas":..,"placed":bool,"path":[..],"uuid":..}]，视图序（文档序，非选择序）
	QStringList mimeTypes() const override;
	QMimeData *mimeData(const QModelIndexList &indexes) const override;
	bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			     const QModelIndex &parent) const override;
	// 恒返回 false：applyTreeOp 已排队同步模型，不让 Qt 再自己搬行（J-3）
	bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			  const QModelIndex &parent) override;
	Qt::DropActions supportedDropActions() const override;
};

class TreeDock : public QWidget {
	Q_OBJECT
public:
	TreeDock();
public slots:
	void rebuild();
private slots:
	void onSceneRenamed(const QString &uuid);
	void onSceneStateChanged();
	void onContextMenu(const QPoint &pos);

private:
	QStandardItem *itemAtSourceIndex(const QModelIndex &proxyIdx) const; // proxy → source item
	NodePath pathOfItem(const QStandardItem *it) const;
	void restoreExpansion();
	void refreshMru(); // store.mru() → mruBar_ 里的可点击 chips（只做主画布）
	// 只改旧/新 program/preview 涉及的行。之前每次切换都遍历整棵树 setFont，
	// 600 场景时这会是 O(N) 的 dataChanged 风暴。
	void applySceneHighlight(const QString &prog, const QString &prev);
	// 三个行为/显示开关那一组。空白区右键菜单与底部「⋯」按钮共用同一份构造——
	// 开关只藏在一个入口里的话，不知道那个入口的人就永远看不到它们。
	void buildSettingsMenu(QMenu &menu);
	void addFolder(const QString &canvas, const NodePath &parent, int index);
	void updateCreateAvailability(); // 搜索过滤时新建入口不可用，并说明原因
	void updateRemoveTooltip();      // 垃圾桶的后果随当前选中项变化
	// chip 宽度按可用宽度均分，dock 被拖宽/拖窄后需要重算，否则要么留白要么冒出滚动条。
	// 用宽度差阈值挡住抖动，也顺带杜绝 refreshMru → 建 chip → 再触发 resize 的回环。
	void resizeEvent(QResizeEvent *e) override;
	void updateHintCap();     // 空状态提示的限高随 dock 高度走，放不下则整段隐藏，见 .cpp
	void updateStatus();      // 过滤态的一句话状态：无匹配 / 搜索中禁拖
	bool hintWanted_ = false; // 树里没有文件夹 = 想显示提示；能不能真显示由 updateHintCap 定
	int mruWidth_ = -1;
	// 菜单和延迟编辑跨事件循环，按身份重新找行，不能捕获可能失效的索引。
	QModelIndex findRowIndex(const QString &key) const;
	QLineEdit *search_ = nullptr;
	QLabel *hint_ = nullptr;           // 无文件夹时的空状态引导，建了第一个就自动隐藏
	QLabel *status_ = nullptr;         // 见 updateStatus()
	QWidget *mruBar_ = nullptr;        // chips 的宿主，装在 mruScroll_ 里
	QScrollArea *mruScroll_ = nullptr; // 切断 chip 宽度对 dock 最小宽度的传导
	QHBoxLayout *mruLayout_ = nullptr;
	// chips 复用：切换场景只改 MRU 顺序，没必要每点一次就销毁重建整条。
	QVector<QToolButton *> mruChips_;
	QToolButton *mruMore_ = nullptr;
	QMenu *mruMoreMenu_ = nullptr;
	QTreeView *view_ = nullptr;
	AnchorModel *model_ = nullptr;
	QSortFilterProxyModel *proxy_ = nullptr;
	// 场景直接用 OBS UUID，文件夹和表头使用带前缀的键。
	QHash<QString, QStandardItem *> items_;
	QString lastProg_, lastPrev_;
	QHash<QString, QIcon> tintedIcons_; // key: 基础图标 cacheKey + 颜色
	QToolButton *btnAddScene_ = nullptr, *btnAddFolder_ = nullptr, *btnRemove_ = nullptr;
	QToolButton *btnSettings_ = nullptr;
	bool rebuilding_ = false;
	quint64 expansionGeneration_ = 0; // 只执行最后一次展开态恢复
	QTimer clickSwitchTimer_;         // 单击切换等过一个双击间隔，避免吞掉双击动作
	QString pendingClickUuid_;
	QString pendingEditKey_; // 新建文件夹后按身份打开编辑器
};
