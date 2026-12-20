/*
 * ScriptsPanel.h - Dockable Project Scripts & Live Performance Macro Panel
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

#ifndef OPENLOOPS_GUI_SCRIPTS_PANEL_H
#define OPENLOOPS_GUI_SCRIPTS_PANEL_H

#include <QPointer>
#include <QWidget>

#include "lmms_export.h"

class QCheckBox;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace lmms
{

class ProjectScriptStore;
class ScriptRunner;

namespace gui
{

class LMMS_EXPORT ScriptsPanel : public QWidget
{
	Q_OBJECT
public:
	explicit ScriptsPanel(ProjectScriptStore* store = nullptr, QWidget* parent = nullptr);
	~ScriptsPanel() override = default;

	void setStore(ProjectScriptStore* store);
	ProjectScriptStore* store() const { return m_store; }
	ScriptRunner* runner() const { return m_runner; }

	int scriptRowCount() const;
	int pinnedMacroButtonCount() const;
	int patternPillCount() const;
	bool isTrustBannerVisible() const;

public slots:
	void refreshAll();
	void refreshPatternStrip();
	void runCurrentScript();
	void stopRunningScript();
	QString captureCurrentPatternToScript();

private:
	void rebuildScriptList();
	void rebuildMacroStrip();
	void rebuildPatternStrip();
	int selectedQuantizeTicks() const;
	void loadScriptIntoEditor(const QString& id);
	void saveEditorToStore();
	void updateTrustAndRunState();
	void appendConsole(const QString& text, bool isError);

	QPointer<ProjectScriptStore> m_store;
	ScriptRunner* m_runner = nullptr;

	QString m_selectedId;
	bool m_loadingEditor = false;

	QFrame* m_trustBanner = nullptr;
	QLabel* m_trustLabel = nullptr;
	QPushButton* m_trustBtn = nullptr;

	QFrame* m_macroBar = nullptr;
	QHBoxLayout* m_macroLayout = nullptr;
	QLabel* m_macroEmptyHint = nullptr;

	QFrame* m_patternBar = nullptr;
	QHBoxLayout* m_patternLayout = nullptr;
	QComboBox* m_quantizeCombo = nullptr;
	QPushButton* m_addPatternBtn = nullptr;
	QPushButton* m_capturePatternBtn = nullptr;

	QListWidget* m_scriptList = nullptr;
	QPushButton* m_newBtn = nullptr;
	QPushButton* m_templateBtn = nullptr;
	QPushButton* m_dupBtn = nullptr;
	QPushButton* m_delBtn = nullptr;

	QLineEdit* m_nameEdit = nullptr;
	QComboBox* m_roleCombo = nullptr;
	QCheckBox* m_pinCheck = nullptr;
	QPushButton* m_runBtn = nullptr;
	QPushButton* m_stopBtn = nullptr;

	QPlainTextEdit* m_editor = nullptr;
	QPlainTextEdit* m_console = nullptr;
	QLabel* m_statusLabel = nullptr;
	QPushButton* m_clearConsoleBtn = nullptr;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_GUI_SCRIPTS_PANEL_H
