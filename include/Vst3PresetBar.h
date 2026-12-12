/*
 * Vst3PresetBar.h - Searchable VST3 preset selector bar (factory programs + .vstpreset files)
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

#ifndef OPENLOOPS_VST3_PRESET_BAR_H
#define OPENLOOPS_VST3_PRESET_BAR_H

#include <atomic>
#include <memory>
#include <vector>

#include <QPointer>
#include <QString>
#include <QWidget>

#include "Vst3ControlBase.h"
#include "Model.h"
#include "lmms_export.h"

class QPushButton;

namespace lmms
{

class Vst3ControlBase;

namespace gui
{

class LMMS_EXPORT Vst3PresetBar : public QWidget
{
	Q_OBJECT
public:
	explicit Vst3PresetBar(Vst3ControlBase* controlBase, QWidget* parent = nullptr);
	~Vst3PresetBar() override;

	//! Refresh discovered presets (lazy by default; call with forceRescan=true to re-index)
	void refreshPresets(bool forceRescan = false);
	//! Drop the cached list (e.g. after the plugin instance was reloaded) and refresh the label
	void invalidatePresets();
	const std::vector<Vst3PresetInfo>& presets() const { return m_presets; }
	int currentPresetIndex() const { return m_currentIndex; }
	bool selectPresetByIndex(int index);

private slots:
	void stepPrevious();
	void stepNext();
	void openPresetBrowser();
	void savePresetPrompt();

private:
	Vst3ControlBase* activeControlBase() const;
	void ensurePresetsLoaded(bool forceRescan = false);
	void updateButtonLabel();
	void syncIndexFromName(const QString& presetName);

	Vst3ControlBase* m_controlBase = nullptr;
	std::shared_ptr<const std::atomic<bool>> m_controlAlive;
	QPointer<Model> m_ownerModel;
	QPushButton* m_prevBtn = nullptr;
	QPushButton* m_presetBtn = nullptr;
	QPushButton* m_nextBtn = nullptr;
	QPushButton* m_saveBtn = nullptr;

	std::vector<Vst3PresetInfo> m_presets;
	bool m_presetsLoaded = false;
	int m_currentIndex = -1;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_VST3_PRESET_BAR_H
