// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "obs_compat.h"
#include <obs.hpp>

namespace ObsCompat {
// libobs 公开了读写接口，但下面三个字段是 OBS 前端约定。菜单打开期间场景可能消失，
// 每次操作都重新按 UUID 获取设置，避免持有已删除的场景。
static constexpr auto kTransition = "transition";
static constexpr auto kDuration = "transition_duration";
static constexpr auto kMultiview = "show_in_multiview";

static OBSDataAutoRelease settingsFor(const QString &uuid)
{
	OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.toUtf8().constData());
	return source ? obs_source_get_private_settings(source) : nullptr;
}

std::optional<SceneSettings> sceneSettings(const QString &uuid)
{
	auto data = settingsFor(uuid);
	if (!data)
		return std::nullopt;
	obs_data_set_default_int(data, kDuration, 300);
	obs_data_set_default_bool(data, kMultiview, true);
	return SceneSettings{QString::fromUtf8(obs_data_get_string(data, kTransition)),
			     static_cast<int>(obs_data_get_int(data, kDuration)), obs_data_get_bool(data, kMultiview)};
}

void setTransition(const QString &uuid, const QString &name)
{
	if (auto data = settingsFor(uuid))
		obs_data_set_string(data, kTransition, name.toUtf8().constData());
}

void setDuration(const QString &uuid, int milliseconds)
{
	if (auto data = settingsFor(uuid))
		obs_data_set_int(data, kDuration, milliseconds);
}

void setShowInMultiview(const QString &uuid, bool visible)
{
	if (auto data = settingsFor(uuid))
		obs_data_set_bool(data, kMultiview, visible);
}
} // namespace ObsCompat
