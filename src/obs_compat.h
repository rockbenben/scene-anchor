// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include <QString>
#include <optional>

namespace ObsCompat {
struct SceneSettings {
	QString transition;
	int durationMs;
	bool showInMultiview;
};

std::optional<SceneSettings> sceneSettings(const QString &uuid);
void setTransition(const QString &uuid, const QString &name);
void setDuration(const QString &uuid, int milliseconds);
void setShowInMultiview(const QString &uuid, bool visible);
} // namespace ObsCompat
