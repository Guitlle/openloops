/*
 * Vst3PluginPanel.h - Shared VST3 plugin panel: header, presets, native editor embed, knob grid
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

#ifndef OPENLOOPS_VST3_PLUGIN_PANEL_H
#define OPENLOOPS_VST3_PLUGIN_PANEL_H

#include <atomic>
#include <memory>

#include <QPointer>
#include <QWidget>

#include "Model.h"
#include "lmms_export.h"

class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace lmms
{

class Vst3ControlBase;
class Vst3PluginInstance;

namespace gui
{

class Vst3PresetBar;

//! Content shared by Vst3InstrumentView and Vst3FxControlDialog.
//! Rebuilds itself whenever the control base reloads its plugin instance.
class LMMS_EXPORT Vst3PluginPanel : public QWidget
{
	Q_OBJECT
public:
	explicit Vst3PluginPanel(Vst3ControlBase* controlBase, QWidget* parent = nullptr);
	~Vst3PluginPanel() override;

	//! Open/close the plugin's native editor (embedded on X11, floating on Wayland/XWayland)
	bool setNativeGuiVisible(bool visible);
	bool isNativeGuiVisible() const;

	//! Disable the automatic editor opening on first show (used by tests)
	void setAutoOpenGui(bool enabled) { m_autoOpenEnabled = enabled; }

	QPushButton* uiButton() const { return m_uiBtn; }
	QPushButton* automateButton() const { return m_automateBtn; }
	Vst3PresetBar* presetBar() const { return m_presetBar; }
	QWidget* embedHost() const { return m_embedHost; }
	QScrollArea* paramsScroll() const { return m_paramsScroll; }
	int knobCount() const { return m_knobCount; }
	int rebuildCount() const { return m_rebuildCount; }

signals:
	//! Emitted when the panel's preferred size changes (editor opened/closed/resized)
	void preferredSizeChanged();

protected:
	void showEvent(QShowEvent* event) override;

private slots:
	void toggleNativeGui(bool checked);
	void automateLastTweaked();

private:
	Vst3ControlBase* activeControlBase() const;
	Vst3PluginInstance* activeInstance() const;
	void rebuild();
	void detachFromInstance();
	void onGuiClosed();
	void onGuiResized(uint32_t w, uint32_t h);
	void updateUiButton(bool open);

	Vst3ControlBase* m_controlBase = nullptr;
	std::shared_ptr<const std::atomic<bool>> m_controlAlive;
	QPointer<Model> m_ownerModel;
	Vst3PluginInstance* m_boundInstance = nullptr;

	QVBoxLayout* m_root = nullptr;
	QPointer<QWidget> m_content;
	QPushButton* m_uiBtn = nullptr;
	QPushButton* m_automateBtn = nullptr;
	Vst3PresetBar* m_presetBar = nullptr;
	QWidget* m_embedHost = nullptr;
	QScrollArea* m_paramsScroll = nullptr;
	int m_knobCount = 0;
	int m_rebuildCount = 0;
	bool m_autoOpenEnabled = true;
	bool m_autoOpenedGui = false;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_VST3_PLUGIN_PANEL_H
