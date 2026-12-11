/*
 * ClapPresetBar.h - Searchable CLAP preset selector bar (native CLAP + user state presets)
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef OPENLOOPS_CLAP_PRESET_BAR_H
#define OPENLOOPS_CLAP_PRESET_BAR_H

#include <atomic>
#include <memory>
#include <vector>

#include <QPointer>
#include <QString>
#include <QWidget>

#include "ClapManager.h"
#include "Model.h"
#include "lmms_export.h"

class QPushButton;

namespace lmms
{

class ClapControlBase;

namespace gui
{

class LMMS_EXPORT ClapPresetBar : public QWidget
{
	Q_OBJECT
public:
	explicit ClapPresetBar(ClapControlBase* controlBase, QWidget* parent = nullptr);
	~ClapPresetBar() override;

	//! Refresh discovered presets (lazy by default; call with forceRescan=true to re-index)
	void refreshPresets(bool forceRescan = false);
	const std::vector<ClapPresetInfo>& presets() const { return m_presets; }
	int currentPresetIndex() const { return m_currentIndex; }
	bool selectPresetByIndex(int index);

private slots:
	void stepPrevious();
	void stepNext();
	void openPresetBrowser();
	void savePresetPrompt();

private:
	ClapControlBase* activeControlBase() const;
	void ensurePresetsLoaded(bool forceRescan = false);
	void updateButtonLabel();
	void syncIndexFromName(const QString& presetName);

	ClapControlBase* m_controlBase = nullptr;
	std::shared_ptr<const std::atomic<bool>> m_controlAlive;
	QPointer<Model> m_ownerModel;
	QPushButton* m_prevBtn = nullptr;
	QPushButton* m_presetBtn = nullptr;
	QPushButton* m_nextBtn = nullptr;
	QPushButton* m_saveBtn = nullptr;

	std::vector<ClapPresetInfo> m_presets;
	bool m_presetsLoaded = false;
	int m_currentIndex = -1;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_CLAP_PRESET_BAR_H
