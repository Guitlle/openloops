/*
 * ScriptsPanel.cpp - Dockable Project Scripts & Live Performance Macro Panel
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

#include "ScriptsPanel.h"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QVBoxLayout>

#include <cmath>
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "ProjectScriptStore.h"
#include "ScriptRunner.h"
#include "Song.h"
#include "TimePos.h"

namespace lmms::gui
{

namespace
{

class PythonSyntaxHighlighter : public QSyntaxHighlighter
{
public:
	explicit PythonSyntaxHighlighter(QTextDocument* parent)
		: QSyntaxHighlighter(parent)
	{
		QTextCharFormat kwFmt;
		kwFmt.setForeground(QColor(QStringLiteral("#38BDF8")));
		kwFmt.setFontWeight(QFont::Bold);

		const QStringList keywords = {
			QStringLiteral("and"), QStringLiteral("as"), QStringLiteral("assert"),
			QStringLiteral("async"), QStringLiteral("await"), QStringLiteral("break"),
			QStringLiteral("class"), QStringLiteral("continue"), QStringLiteral("def"),
			QStringLiteral("del"), QStringLiteral("elif"), QStringLiteral("else"),
			QStringLiteral("except"), QStringLiteral("False"), QStringLiteral("finally"),
			QStringLiteral("for"), QStringLiteral("from"), QStringLiteral("global"),
			QStringLiteral("if"), QStringLiteral("import"), QStringLiteral("in"),
			QStringLiteral("is"), QStringLiteral("lambda"), QStringLiteral("None"),
			QStringLiteral("nonlocal"), QStringLiteral("not"), QStringLiteral("or"),
			QStringLiteral("pass"), QStringLiteral("raise"), QStringLiteral("return"),
			QStringLiteral("True"), QStringLiteral("try"), QStringLiteral("while"),
			QStringLiteral("with"), QStringLiteral("yield")
		};
		for (const QString& kw : keywords)
		{
			m_rules.push_back({QRegularExpression(QStringLiteral("\\b%1\\b").arg(kw)), kwFmt});
		}

		QTextCharFormat numFmt;
		numFmt.setForeground(QColor(QStringLiteral("#F59E0B")));
		m_rules.push_back({QRegularExpression(QStringLiteral("\\b[0-9]+(\\.[0-9]+)?\\b")), numFmt});

		QTextCharFormat strFmt;
		strFmt.setForeground(QColor(QStringLiteral("#4ADE80")));
		m_rules.push_back({QRegularExpression(QStringLiteral("\"[^\"\\\\]*(\\\\.[^\"\\\\]*)*\"")), strFmt});
		m_rules.push_back({QRegularExpression(QStringLiteral("'[^'\\\\]*(\\\\.[^'\\\\]*)*'")), strFmt});

		QTextCharFormat commentFmt;
		commentFmt.setForeground(QColor(QStringLiteral("#64748B")));
		commentFmt.setFontItalic(true);
		m_rules.push_back({QRegularExpression(QStringLiteral("#[^\n]*")), commentFmt});
	}

protected:
	void highlightBlock(const QString& text) override
	{
		for (const auto& rule : m_rules)
		{
			auto it = rule.pattern.globalMatch(text);
			while (it.hasNext())
			{
				const auto match = it.next();
				setFormat(match.capturedStart(), match.capturedLength(), rule.format);
			}
		}
	}

private:
	struct Rule
	{
		QRegularExpression pattern;
		QTextCharFormat format;
	};
	std::vector<Rule> m_rules;
};

} // namespace

ScriptsPanel::ScriptsPanel(ProjectScriptStore* store, QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("ScriptsPanel"));
	setWindowTitle(tr("Project Scripts"));
	setMinimumSize(420, 260);

	setStyleSheet(QStringLiteral(
		"#ScriptsPanel { background: #14181F; color: #E2E8F0; }"
		"#ScriptsPanel QPushButton {"
		"  background: #1E2532; color: #E2E8F0; border: 1px solid #2E3A4E;"
		"  border-radius: 4px; padding: 3px 9px; font-size: 11px; font-weight: 600;"
		"}"
		"#ScriptsPanel QPushButton:hover { background: #283347; border-color: #38BDF8; }"
		"#ScriptsPanel QPushButton:disabled { color: #5A677A; background: #171C26; border-color: #222B3A; }"
		"#ScriptsPanel QPushButton#runScriptBtn { background: #0E3A4D; border-color: #0284C7; color: #7DD3FC; }"
		"#ScriptsPanel QPushButton#runScriptBtn:hover { background: #134E68; color: #FFFFFF; }"
		"#ScriptsPanel QPushButton#stopScriptBtn { background: #3D1A1F; border-color: #991B1B; color: #FCA5A5; }"
		"#ScriptsPanel QPushButton#stopScriptBtn:hover { background: #5B232B; color: #FFFFFF; }"
		"#ScriptsPanel QPushButton#pinnedMacroBtn {"
		"  background: #18263A; border-color: #2B4C73; color: #BAE6FD; padding: 3px 10px;"
		"}"
		"#ScriptsPanel QPushButton#pinnedMacroBtn:hover { background: #1E3A5F; border-color: #38BDF8; color: #FFFFFF; }"
		"#ScriptsPanel QPushButton#patternPillBtn {"
		"  background: #171D28; border-color: #2A3548; color: #CBD5E1; padding: 2px 9px;"
		"}"
		"#ScriptsPanel QPushButton#patternPillBtn:hover { background: #222C3D; border-color: #38BDF8; color: #FFFFFF; }"
		"#ScriptsPanel QPushButton#patternPillBtn[active=\"true\"] {"
		"  background: #0E3A4D; border-color: #38BDF8; color: #E0F2FE; font-weight: 700;"
		"}"
		"#ScriptsPanel QPushButton#patternPillBtn[queued=\"true\"] {"
		"  background: #3B2710; border-color: #F59E0B; color: #FDE68A; font-weight: 700;"
		"}"
		"#ScriptsPanel QLineEdit, #ScriptsPanel QComboBox {"
		"  background: #10141B; color: #E2E8F0; border: 1px solid #253042; border-radius: 4px;"
		"  padding: 3px 6px; font-size: 11px;"
		"}"
		"#ScriptsPanel QListWidget {"
		"  background: #10141B; border: 1px solid #253042; border-radius: 4px; outline: none; font-size: 11px;"
		"}"
		"#ScriptsPanel QListWidget::item { padding: 5px 8px; border-bottom: 1px solid #19202C; }"
		"#ScriptsPanel QListWidget::item:hover { background: #1B2536; }"
		"#ScriptsPanel QListWidget::item:selected { background: #16334D; color: #F8FAFC; }"
		"#ScriptsPanel QPlainTextEdit {"
		"  background: #0D1117; color: #E2E8F0; border: 1px solid #253042; border-radius: 4px;"
		"}"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(6);

	// 1. Project Trust Gate Banner (shown only when untrusted scripts were loaded from disk)
	m_trustBanner = new QFrame(this);
	m_trustBanner->setObjectName(QStringLiteral("scriptTrustBanner"));
	m_trustBanner->setStyleSheet(QStringLiteral(
		"#scriptTrustBanner { background: #3B2710; border: 1px solid #B45309; border-radius: 4px; }"
		"#scriptTrustBanner QLabel { color: #FDE68A; font-size: 11px; font-weight: 600; }"
		"#scriptTrustBanner QPushButton { background: #B45309; color: #FFFBEB; border: 1px solid #D97706; }"
		"#scriptTrustBanner QPushButton:hover { background: #D97706; }"));
	auto* trustRow = new QHBoxLayout(m_trustBanner);
	trustRow->setContentsMargins(8, 5, 8, 5);
	trustRow->setSpacing(8);
	m_trustLabel = new QLabel(m_trustBanner);
	m_trustLabel->setWordWrap(true);
	m_trustBtn = new QPushButton(tr("Trust Project Scripts"), m_trustBanner);
	connect(m_trustBtn, &QPushButton::clicked, this, [this]() {
		if (m_store) { m_store->setTrusted(true); }
	});
	trustRow->addWidget(m_trustLabel, 1);
	trustRow->addWidget(m_trustBtn);
	m_trustBanner->hide();
	root->addWidget(m_trustBanner);

	// 2. Pinned One-Shot Performance Macro Bar
	m_macroBar = new QFrame(this);
	m_macroBar->setObjectName(QStringLiteral("pinnedMacroBar"));
	m_macroBar->setStyleSheet(QStringLiteral(
		"#pinnedMacroBar { background: #0F131A; border: 1px solid #222B3A; border-radius: 4px; }"));
	auto* macroOuter = new QHBoxLayout(m_macroBar);
	macroOuter->setContentsMargins(6, 4, 6, 4);
	macroOuter->setSpacing(6);

	auto* macroTag = new QLabel(tr("MACROS"), m_macroBar);
	macroTag->setStyleSheet(QStringLiteral("color: #64748B; font-size: 10px; font-weight: 700; letter-spacing: 0.5px;"));
	macroOuter->addWidget(macroTag);

	auto* macroScroll = new QScrollArea(m_macroBar);
	macroScroll->setWidgetResizable(true);
	macroScroll->setFrameShape(QFrame::NoFrame);
	macroScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	macroScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	macroScroll->setFixedHeight(28);
	macroScroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));

	auto* macroInner = new QWidget(macroScroll);
	macroInner->setStyleSheet(QStringLiteral("background: transparent;"));
	m_macroLayout = new QHBoxLayout(macroInner);
	m_macroLayout->setContentsMargins(0, 0, 0, 0);
	m_macroLayout->setSpacing(5);
	m_macroEmptyHint = new QLabel(tr("Pin any script to trigger it live with 1 click"), macroInner);
	m_macroEmptyHint->setStyleSheet(QStringLiteral("color: #475569; font-size: 10px; font-style: italic;"));
	m_macroLayout->addWidget(m_macroEmptyHint);
	m_macroLayout->addStretch(1);
	macroScroll->setWidget(macroInner);
	macroOuter->addWidget(macroScroll, 1);
	root->addWidget(m_macroBar);

	// 2b. Live Pattern Queue Strip (click any pattern pill to queue quantized transition)
	m_patternBar = new QFrame(this);
	m_patternBar->setObjectName(QStringLiteral("patternQueueBar"));
	m_patternBar->setStyleSheet(QStringLiteral(
		"#patternQueueBar { background: #0F131A; border: 1px solid #222B3A; border-radius: 4px; }"));
	auto* patOuter = new QHBoxLayout(m_patternBar);
	patOuter->setContentsMargins(6, 4, 6, 4);
	patOuter->setSpacing(6);

	auto* patTag = new QLabel(tr("PATTERNS"), m_patternBar);
	patTag->setStyleSheet(QStringLiteral("color: #64748B; font-size: 10px; font-weight: 700; letter-spacing: 0.5px;"));
	patOuter->addWidget(patTag);

	auto* patScroll = new QScrollArea(m_patternBar);
	patScroll->setWidgetResizable(true);
	patScroll->setFrameShape(QFrame::NoFrame);
	patScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	patScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	patScroll->setFixedHeight(26);
	patScroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));

	auto* patInner = new QWidget(patScroll);
	patInner->setStyleSheet(QStringLiteral("background: transparent;"));
	m_patternLayout = new QHBoxLayout(patInner);
	m_patternLayout->setContentsMargins(0, 0, 0, 0);
	m_patternLayout->setSpacing(5);
	m_patternLayout->addStretch(1);
	patScroll->setWidget(patInner);
	patOuter->addWidget(patScroll, 1);

	m_addPatternBtn = new QPushButton(tr("+ Pat"), m_patternBar);
	m_addPatternBtn->setFixedHeight(22);
	m_addPatternBtn->setToolTip(tr("Add a new pattern to PatternStore"));
	connect(m_addPatternBtn, &QPushButton::clicked, this, [this]() {
		if (auto* song = Engine::getSong())
		{
			song->addPatternTrack();
			refreshPatternStrip();
		}
	});
	patOuter->addWidget(m_addPatternBtn);

	m_capturePatternBtn = new QPushButton(tr("Capture </>"), m_patternBar);
	m_capturePatternBtn->setFixedHeight(22);
	m_capturePatternBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #172536; color: #7DD3FC; border: 1px solid #38BDF8; "
		"border-radius: 3px; padding: 1px 7px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background: #0284C7; color: #FFFFFF; }"));
	m_capturePatternBtn->setToolTip(tr("Snapshot the active Pattern Editor </> Live-Code & step rows into a new runnable/pinnable Python script"));
	connect(m_capturePatternBtn, &QPushButton::clicked, this, &ScriptsPanel::captureCurrentPatternToScript);
	patOuter->addWidget(m_capturePatternBtn);

	m_quantizeCombo = new QComboBox(m_patternBar);
	m_quantizeCombo->setFixedHeight(22);
	m_quantizeCombo->setToolTip(tr("Quantize boundary for live pattern switching"));
	m_quantizeCombo->addItem(tr("Q: 1 Bar"), QStringLiteral("1 bar"));
	m_quantizeCombo->addItem(tr("Q: 4 Bars"), QStringLiteral("4 bars"));
	m_quantizeCombo->addItem(tr("Q: 1 Beat"), QStringLiteral("1 beat"));
	m_quantizeCombo->addItem(tr("Q: End"), QStringLiteral("end"));
	m_quantizeCombo->addItem(tr("Q: Now"), QStringLiteral("now"));
	patOuter->addWidget(m_quantizeCombo);

	root->addWidget(m_patternBar);

	// 3. Main Horizontal Splitter (Left: script list, Right: editor + output console)
	auto* hSplit = new QSplitter(Qt::Horizontal, this);
	hSplit->setChildrenCollapsible(false);

	// Left pane
	auto* leftPane = new QWidget(hSplit);
	auto* leftLayout = new QVBoxLayout(leftPane);
	leftLayout->setContentsMargins(0, 0, 0, 0);
	leftLayout->setSpacing(4);

	m_scriptList = new QListWidget(leftPane);
	m_scriptList->setSelectionMode(QAbstractItemView::SingleSelection);
	connect(m_scriptList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* cur, QListWidgetItem*) {
		if (!cur)
		{
			loadScriptIntoEditor({});
			return;
		}
		loadScriptIntoEditor(cur->data(Qt::UserRole).toString());
	});
	leftLayout->addWidget(m_scriptList, 1);

	auto* listBtnRow = new QHBoxLayout();
	listBtnRow->setSpacing(4);
	m_newBtn = new QPushButton(tr("+ New"), leftPane);
	m_templateBtn = new QPushButton(tr("Templates ▾"), leftPane);
	m_templateBtn->setToolTip(tr("Insert built-in Live Rigs, Pattern Scripts, Performance Macros, or Utilities"));
	m_dupBtn = new QPushButton(tr("Dup"), leftPane);
	m_delBtn = new QPushButton(tr("Del"), leftPane);

	auto* templateMenu = new QMenu(m_templateBtn);
	QMap<QString, QMenu*> catMenus;
	for (const auto& tmpl : ProjectScriptStore::builtinTemplates())
	{
		QMenu* sub = catMenus.value(tmpl.category, nullptr);
		if (!sub)
		{
			sub = templateMenu->addMenu(tmpl.category);
			catMenus.insert(tmpl.category, sub);
		}
		auto* act = sub->addAction(tmpl.name);
		act->setToolTip(tmpl.description);
		connect(act, &QAction::triggered, this, [this, tmpl]() {
			if (!m_store) { return; }
			ProjectScript s;
			s.name = tmpl.name;
			s.role = tmpl.role;
			s.pinned = tmpl.pinned;
			s.code = tmpl.code;
			m_selectedId = m_store->addScript(s);
			if (auto* song = Engine::getSong()) { song->setModified(); }
			rebuildScriptList();
			loadScriptIntoEditor(m_selectedId);
		});
	}
	m_templateBtn->setMenu(templateMenu);

	connect(m_newBtn, &QPushButton::clicked, this, [this]() {
		if (!m_store) { return; }
		ProjectScript s;
		s.name = tr("script_%1").arg(m_store->count() + 1);
		s.role = ScriptRole::LivePattern;
		s.code = ProjectScriptStore::defaultStarterCode(s.role);
		m_selectedId = m_store->addScript(s);
		if (auto* song = Engine::getSong()) { song->setModified(); }
		rebuildScriptList();
		loadScriptIntoEditor(m_selectedId);
	});
	connect(m_dupBtn, &QPushButton::clicked, this, [this]() {
		if (!m_store || m_selectedId.isEmpty()) { return; }
		m_selectedId = m_store->duplicateScript(m_selectedId);
		if (auto* song = Engine::getSong()) { song->setModified(); }
		rebuildScriptList();
		loadScriptIntoEditor(m_selectedId);
	});
	connect(m_delBtn, &QPushButton::clicked, this, [this]() {
		if (!m_store || m_selectedId.isEmpty()) { return; }
		const QString toRemove = m_selectedId;
		m_selectedId.clear();
		m_store->removeScript(toRemove);
		if (auto* song = Engine::getSong()) { song->setModified(); }
	});

	listBtnRow->addWidget(m_newBtn);
	listBtnRow->addWidget(m_templateBtn);
	listBtnRow->addWidget(m_dupBtn);
	listBtnRow->addWidget(m_delBtn);
	leftLayout->addLayout(listBtnRow);
	leftPane->setMinimumWidth(150);
	leftPane->setMaximumWidth(260);
	hSplit->addWidget(leftPane);

	// Right pane (header + vertical splitter of editor / console)
	auto* rightPane = new QWidget(hSplit);
	auto* rightLayout = new QVBoxLayout(rightPane);
	rightLayout->setContentsMargins(0, 0, 0, 0);
	rightLayout->setSpacing(5);

	auto* metaRow = new QHBoxLayout();
	metaRow->setSpacing(6);

	m_nameEdit = new QLineEdit(rightPane);
	m_nameEdit->setPlaceholderText(tr("Script name..."));
	connect(m_nameEdit, &QLineEdit::editingFinished, this, &ScriptsPanel::saveEditorToStore);

	m_roleCombo = new QComboBox(rightPane);
	m_roleCombo->addItem(ProjectScriptStore::roleDisplayName(ScriptRole::LivePattern), static_cast<int>(ScriptRole::LivePattern));
	m_roleCombo->addItem(ProjectScriptStore::roleDisplayName(ScriptRole::Macro), static_cast<int>(ScriptRole::Macro));
	m_roleCombo->addItem(ProjectScriptStore::roleDisplayName(ScriptRole::Setup), static_cast<int>(ScriptRole::Setup));
	m_roleCombo->addItem(ProjectScriptStore::roleDisplayName(ScriptRole::Utility), static_cast<int>(ScriptRole::Utility));
	connect(m_roleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
		saveEditorToStore();
	});

	m_pinCheck = new QCheckBox(tr("Pin Macro"), rightPane);
	m_pinCheck->setToolTip(tr("Pin this script as a 1-click live trigger button in the top macro bar"));
	connect(m_pinCheck, &QCheckBox::toggled, this, [this](bool) {
		saveEditorToStore();
	});

	m_runBtn = new QPushButton(tr("▶ Run"), rightPane);
	m_runBtn->setObjectName(QStringLiteral("runScriptBtn"));
	m_runBtn->setToolTip(tr("Run active script in isolated subprocess (Ctrl+Enter) — single Undo step"));
	connect(m_runBtn, &QPushButton::clicked, this, &ScriptsPanel::runCurrentScript);

	m_stopBtn = new QPushButton(tr("■ Stop"), rightPane);
	m_stopBtn->setObjectName(QStringLiteral("stopScriptBtn"));
	m_stopBtn->setToolTip(tr("Terminate running script"));
	m_stopBtn->setEnabled(false);
	connect(m_stopBtn, &QPushButton::clicked, this, &ScriptsPanel::stopRunningScript);

	metaRow->addWidget(m_nameEdit, 1);
	metaRow->addWidget(m_roleCombo);
	metaRow->addWidget(m_pinCheck);
	metaRow->addWidget(m_runBtn);
	metaRow->addWidget(m_stopBtn);
	rightLayout->addLayout(metaRow);

	auto* vSplit = new QSplitter(Qt::Vertical, rightPane);
	vSplit->setChildrenCollapsible(false);

	m_editor = new QPlainTextEdit(vSplit);
	QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	mono.setPointSize(10);
	m_editor->setFont(mono);
	m_editor->setTabStopDistance(QFontMetricsF(mono).horizontalAdvance(QLatin1Char(' ')) * 4.0);
	m_editor->setPlaceholderText(tr("Click '+ New' to create a project script..."));
	new PythonSyntaxHighlighter(m_editor->document());
	connect(m_editor, &QPlainTextEdit::textChanged, this, &ScriptsPanel::saveEditorToStore);

	auto* runShortcut1 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), m_editor);
	runShortcut1->setContext(Qt::WidgetShortcut);
	connect(runShortcut1, &QShortcut::activated, this, &ScriptsPanel::runCurrentScript);

	auto* runShortcut2 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), m_editor);
	runShortcut2->setContext(Qt::WidgetShortcut);
	connect(runShortcut2, &QShortcut::activated, this, &ScriptsPanel::runCurrentScript);

	vSplit->addWidget(m_editor);

	// Output console
	auto* consoleWrap = new QWidget(vSplit);
	auto* consoleLayout = new QVBoxLayout(consoleWrap);
	consoleLayout->setContentsMargins(0, 0, 0, 0);
	consoleLayout->setSpacing(3);

	auto* consoleHeader = new QHBoxLayout();
	m_statusLabel = new QLabel(tr("Ready"), consoleWrap);
	m_statusLabel->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 10px; font-weight: 600;"));
	m_clearConsoleBtn = new QPushButton(tr("Clear"), consoleWrap);
	m_clearConsoleBtn->setFixedHeight(20);
	connect(m_clearConsoleBtn, &QPushButton::clicked, this, [this]() {
		if (m_console) { m_console->clear(); }
	});
	consoleHeader->addWidget(m_statusLabel, 1);
	consoleHeader->addWidget(m_clearConsoleBtn);
	consoleLayout->addLayout(consoleHeader);

	m_console = new QPlainTextEdit(consoleWrap);
	m_console->setReadOnly(true);
	QFont consoleFont = mono;
	consoleFont.setPointSize(9);
	m_console->setFont(consoleFont);
	m_console->setMaximumBlockCount(500);
	consoleLayout->addWidget(m_console, 1);

	vSplit->addWidget(consoleWrap);
	vSplit->setStretchFactor(0, 3);
	vSplit->setStretchFactor(1, 1);
	rightLayout->addWidget(vSplit, 1);

	hSplit->addWidget(rightPane);
	hSplit->setStretchFactor(0, 1);
	hSplit->setStretchFactor(1, 3);
	root->addWidget(hSplit, 1);

	ProjectScriptStore* initialStore = store;
	if (!initialStore && Engine::getSong())
	{
		initialStore = Engine::getSong()->scriptStore();
	}
	setStore(initialStore);

	if (auto* song = Engine::getSong())
	{
		connect(song, &Song::queuedPatternChanged, this, &ScriptsPanel::refreshPatternStrip);
		connect(song, &Song::projectLoaded, this, &ScriptsPanel::refreshPatternStrip);
		connect(song, &TrackContainer::trackAdded, this, &ScriptsPanel::refreshPatternStrip);
		connect(song, &Song::playbackStateChanged, this, &ScriptsPanel::refreshPatternStrip);
	}
	if (auto* ps = Engine::patternStore())
	{
		connect(ps, &PatternStore::trackUpdated, this, &ScriptsPanel::refreshPatternStrip);
	}
	refreshPatternStrip();
}

void ScriptsPanel::setStore(ProjectScriptStore* store)
{
	if (m_store)
	{
		disconnect(m_store, nullptr, this, nullptr);
	}
	if (m_runner)
	{
		m_runner->stop();
		m_runner->deleteLater();
		m_runner = nullptr;
	}

	m_store = store;
	if (m_store)
	{
		m_runner = new ScriptRunner(m_store, this);
		connect(m_store, &ProjectScriptStore::scriptsChanged, this, &ScriptsPanel::refreshAll);
		connect(m_store, &ProjectScriptStore::trustChanged, this, [this](bool) {
			updateTrustAndRunState();
		});
		connect(m_runner, &ScriptRunner::started, this, [this](const QString&, const QString& name) {
			m_statusLabel->setText(tr("Running: %1...").arg(name));
			appendConsole(tr("── Running '%1' ──\n").arg(name), false);
		});
		connect(m_runner, &ScriptRunner::outputReceived, this, &ScriptsPanel::appendConsole);
		connect(m_runner, &ScriptRunner::finished, this,
			[this](const QString&, const QString& name, int exitCode, bool crashed) {
				if (crashed || exitCode != 0)
				{
					m_statusLabel->setText(tr("Failed: %1 (exit %2)").arg(name).arg(exitCode));
					appendConsole(tr("── '%1' exited with code %2 ──\n").arg(name).arg(exitCode), true);
				}
				else
				{
					m_statusLabel->setText(tr("Done: %1 (Undoable with Ctrl+Z)").arg(name));
					appendConsole(tr("── '%1' finished (OK) ──\n").arg(name), false);
				}
			});
		connect(m_runner, &ScriptRunner::runningChanged, this, [this](bool) {
			updateTrustAndRunState();
		});
	}

	m_selectedId.clear();
	refreshAll();
}

int ScriptsPanel::scriptRowCount() const
{
	return m_scriptList ? m_scriptList->count() : 0;
}

int ScriptsPanel::pinnedMacroButtonCount() const
{
	if (!m_macroLayout) { return 0; }
	int count = 0;
	for (int i = 0; i < m_macroLayout->count(); ++i)
	{
		if (auto* btn = qobject_cast<QPushButton*>(m_macroLayout->itemAt(i)->widget()))
		{
			if (btn->objectName() == QLatin1String("pinnedMacroBtn"))
			{
				++count;
			}
		}
	}
	return count;
}

int ScriptsPanel::patternPillCount() const
{
	if (!m_patternLayout) { return 0; }
	int count = 0;
	for (int i = 0; i < m_patternLayout->count(); ++i)
	{
		if (auto* btn = qobject_cast<QPushButton*>(m_patternLayout->itemAt(i)->widget()))
		{
			if (btn->objectName() == QLatin1String("patternPillBtn"))
			{
				++count;
			}
		}
	}
	return count;
}

bool ScriptsPanel::isTrustBannerVisible() const
{
	return m_trustBanner && !m_trustBanner->isHidden();
}

void ScriptsPanel::refreshAll()
{
	if (m_loadingEditor) { return; }
	rebuildScriptList();
	rebuildMacroStrip();
	rebuildPatternStrip();
	updateTrustAndRunState();
}

void ScriptsPanel::refreshPatternStrip()
{
	rebuildPatternStrip();
}

int ScriptsPanel::selectedQuantizeTicks() const
{
	const int ticksPerBar = std::max(1, TimePos::ticksPerBar());
	const int num = Engine::getSong() ? std::max(1, Engine::getSong()->getTimeSigModel().getNumerator()) : 4;
	const int ticksPerBeat = std::max(1, ticksPerBar / num);

	const QString mode = m_quantizeCombo ? m_quantizeCombo->currentData().toString() : QStringLiteral("1 bar");
	if (mode == QLatin1String("now")) { return -1; }
	if (mode == QLatin1String("end")) { return 0; }
	if (mode == QLatin1String("1 beat")) { return ticksPerBeat; }
	if (mode == QLatin1String("4 bars")) { return ticksPerBar * 4; }
	return ticksPerBar;
}

void ScriptsPanel::rebuildPatternStrip()
{
	if (!m_patternLayout) { return; }

	for (int i = m_patternLayout->count() - 1; i >= 0; --i)
	{
		QLayoutItem* item = m_patternLayout->itemAt(i);
		if (auto* btn = qobject_cast<QPushButton*>(item->widget()))
		{
			if (btn->objectName() == QLatin1String("patternPillBtn"))
			{
				m_patternLayout->removeItem(item);
				delete btn;
				delete item;
			}
		}
	}

	auto* ps = Engine::patternStore();
	auto* song = Engine::getSong();
	if (!ps || !song) { return; }

	const int count = ps->numOfPatterns();
	const int cur = ps->currentPattern();
	const int queued = song->queuedPattern();

	for (int i = 0; i < count; ++i)
	{
		PatternTrack* pt = PatternTrack::findPatternTrack(i);
		const QString name = pt ? pt->name() : tr("Pattern %1").arg(i);
		const bool isActive = (i == cur);
		const bool isQueued = (i == queued);

		const QString label = isQueued ? QStringLiteral("⏳ %1").arg(name) : name;
		auto* btn = new QPushButton(label, m_patternBar);
		btn->setObjectName(QStringLiteral("patternPillBtn"));
		btn->setProperty("active", isActive);
		btn->setProperty("queued", isQueued);
		btn->setFixedHeight(22);
		btn->setToolTip(isQueued
			? tr("Queued — click again to cancel")
			: tr("Click to queue '%1' on the selected quantize boundary").arg(name));
		connect(btn, &QPushButton::clicked, this, [this, i]() {
			auto* s = Engine::getSong();
			if (!s) { return; }
			if (s->queuedPattern() == i)
			{
				s->cancelQueuedPattern();
			}
			else
			{
				s->queuePattern(i, selectedQuantizeTicks());
			}
			refreshPatternStrip();
		});
		m_patternLayout->insertWidget(i, btn);
	}
}

void ScriptsPanel::rebuildScriptList()
{
	if (!m_scriptList) { return; }
	const QSignalBlocker blocker(m_scriptList);
	m_scriptList->clear();

	if (!m_store || m_store->empty())
	{
		m_selectedId.clear();
		loadScriptIntoEditor({});
		return;
	}

	int selectRow = -1;
	const auto& scripts = m_store->scripts();
	for (size_t i = 0; i < scripts.size(); ++i)
	{
		const auto& s = scripts[i];
		const QString pinMark = s.pinned ? QStringLiteral("★ ") : QString();
		const QString label = QStringLiteral("%1[%2] %3")
			.arg(pinMark, ProjectScriptStore::roleBadge(s.role), s.name);
		auto* item = new QListWidgetItem(label, m_scriptList);
		item->setData(Qt::UserRole, s.id);
		if (s.id == m_selectedId)
		{
			selectRow = static_cast<int>(i);
		}
	}

	if (selectRow < 0 && m_scriptList->count() > 0)
	{
		selectRow = 0;
		m_selectedId = m_scriptList->item(0)->data(Qt::UserRole).toString();
	}
	if (selectRow >= 0)
	{
		m_scriptList->setCurrentRow(selectRow);
		loadScriptIntoEditor(m_selectedId);
	}
}

void ScriptsPanel::rebuildMacroStrip()
{
	if (!m_macroLayout) { return; }

	// Remove previous macro buttons (keep m_macroEmptyHint and trailing stretch)
	for (int i = m_macroLayout->count() - 1; i >= 0; --i)
	{
		QLayoutItem* item = m_macroLayout->itemAt(i);
		if (auto* btn = qobject_cast<QPushButton*>(item->widget()))
		{
			if (btn->objectName() == QLatin1String("pinnedMacroBtn"))
			{
				m_macroLayout->removeItem(item);
				delete btn;
				delete item;
			}
		}
	}

	int pinnedCount = 0;
	if (m_store)
	{
		for (const auto& s : m_store->scripts())
		{
			if (!s.pinned) { continue; }
			auto* btn = new QPushButton(QStringLiteral("▶ %1").arg(s.name), m_macroBar);
			btn->setObjectName(QStringLiteral("pinnedMacroBtn"));
			btn->setFixedHeight(22);
			btn->setToolTip(tr("Trigger '%1' live (single Undo step)").arg(s.name));
			const QString scriptId = s.id;
			connect(btn, &QPushButton::clicked, this, [this, scriptId]() {
				if (m_runner) { m_runner->runScript(scriptId); }
			});
			m_macroLayout->insertWidget(pinnedCount, btn);
			++pinnedCount;
		}
	}

	if (m_macroEmptyHint)
	{
		m_macroEmptyHint->setVisible(pinnedCount == 0);
	}
}

void ScriptsPanel::loadScriptIntoEditor(const QString& id)
{
	m_loadingEditor = true;
	m_selectedId = id;

	const ProjectScript* s = (m_store && !id.isEmpty()) ? m_store->findById(id) : nullptr;
	const bool hasScript = (s != nullptr);

	m_nameEdit->setEnabled(hasScript);
	m_roleCombo->setEnabled(hasScript);
	m_pinCheck->setEnabled(hasScript);
	m_editor->setEnabled(hasScript);
	m_dupBtn->setEnabled(hasScript);
	m_delBtn->setEnabled(hasScript);

	const QSignalBlocker b1(m_nameEdit);
	const QSignalBlocker b2(m_roleCombo);
	const QSignalBlocker b3(m_pinCheck);
	const QSignalBlocker b4(m_editor);

	if (s)
	{
		m_nameEdit->setText(s->name);
		const int roleIdx = m_roleCombo->findData(static_cast<int>(s->role));
		if (roleIdx >= 0) { m_roleCombo->setCurrentIndex(roleIdx); }
		m_pinCheck->setChecked(s->pinned);
		if (m_editor->toPlainText() != s->code)
		{
			m_editor->setPlainText(s->code);
		}
	}
	else
	{
		m_nameEdit->clear();
		m_pinCheck->setChecked(false);
		m_editor->clear();
	}

	m_loadingEditor = false;
	updateTrustAndRunState();
}

void ScriptsPanel::saveEditorToStore()
{
	if (m_loadingEditor || !m_store || m_selectedId.isEmpty()) { return; }
	const ProjectScript* existing = m_store->findById(m_selectedId);
	if (!existing) { return; }

	ProjectScript updated = *existing;
	updated.name = m_nameEdit->text().trimmed().isEmpty() ? existing->name : m_nameEdit->text().trimmed();
	updated.role = static_cast<ScriptRole>(m_roleCombo->currentData().toInt());
	updated.pinned = m_pinCheck->isChecked();
	updated.code = m_editor->toPlainText();

	const bool metaChanged = (updated.name != existing->name)
		|| (updated.role != existing->role)
		|| (updated.pinned != existing->pinned);

	m_loadingEditor = true;
	m_store->updateScript(updated);
	m_loadingEditor = false;

	if (auto* song = Engine::getSong()) { song->setModified(); }

	if (metaChanged)
	{
		// Update list item label & macro strip without resetting editor cursor
		for (int i = 0; i < m_scriptList->count(); ++i)
		{
			auto* item = m_scriptList->item(i);
			if (item && item->data(Qt::UserRole).toString() == updated.id)
			{
				const QString pinMark = updated.pinned ? QStringLiteral("★ ") : QString();
				item->setText(QStringLiteral("%1[%2] %3")
					.arg(pinMark, ProjectScriptStore::roleBadge(updated.role), updated.name));
				break;
			}
		}
		rebuildMacroStrip();
		updateTrustAndRunState();
	}
}

void ScriptsPanel::updateTrustAndRunState()
{
	const bool trusted = !m_store || m_store->isTrusted();
	const bool running = m_runner && m_runner->isRunning();
	const bool hasSelected = m_store && !m_selectedId.isEmpty() && m_store->findById(m_selectedId) != nullptr;

	if (m_trustBanner)
	{
		const bool showBanner = m_store && !trusted;
		m_trustBanner->setVisible(showBanner);
		if (showBanner && m_trustLabel)
		{
			if (m_store->empty())
			{
				m_trustLabel->setText(tr("This project contains Python Trigger Track code loaded from disk. "
					"Review triggers before enabling execution."));
			}
			else
			{
				m_trustLabel->setText(tr("This project contains %1 script(s) loaded from disk. "
					"Review them before enabling execution.").arg(m_store->count()));
			}
		}
	}

	if (m_runBtn) { m_runBtn->setEnabled(trusted && !running && hasSelected); }
	if (m_stopBtn) { m_stopBtn->setEnabled(running); }

	if (m_macroLayout)
	{
		for (int i = 0; i < m_macroLayout->count(); ++i)
		{
			if (auto* btn = qobject_cast<QPushButton*>(m_macroLayout->itemAt(i)->widget()))
			{
				if (btn->objectName() == QLatin1String("pinnedMacroBtn"))
				{
					btn->setEnabled(trusted && !running);
				}
			}
		}
	}
}

void ScriptsPanel::runCurrentScript()
{
	if (!m_runner || m_selectedId.isEmpty()) { return; }
	saveEditorToStore();
	m_runner->runScript(m_selectedId);
}

void ScriptsPanel::stopRunningScript()
{
	if (m_runner) { m_runner->stop(); }
}

void ScriptsPanel::appendConsole(const QString& text, bool isError)
{
	if (!m_console || text.isEmpty()) { return; }
	QTextCursor cursor = m_console->textCursor();
	cursor.movePosition(QTextCursor::End);
	QTextCharFormat fmt;
	fmt.setForeground(isError ? QColor(QStringLiteral("#F87171")) : QColor(QStringLiteral("#CBD5E1")));
	cursor.setCharFormat(fmt);
	cursor.insertText(text);
	m_console->setTextCursor(cursor);
	m_console->ensureCursorVisible();
}

QString ScriptsPanel::captureCurrentPatternToScript()
{
	if (!m_store) { return {}; }
	auto* ps = Engine::patternStore();
	if (!ps) { return {}; }

	const int curPat = ps->currentPattern();
	PatternTrack* pt = PatternTrack::findPatternTrack(curPat);
	const QString patName = (pt && !pt->name().isEmpty())
		? pt->name()
		: QStringLiteral("Pattern %1").arg(curPat + 1);

	auto pyQuote = [](QString s) -> QString {
		s.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
		s.replace(QLatin1Char('\''), QStringLiteral("\\'"));
		return QStringLiteral("'%1'").arg(s);
	};

	QString code;
	code += QStringLiteral("from openloops import Studio\n\n");
	code += QStringLiteral("# Captured from Pattern Editor: %1\n").arg(patName);
	code += QStringLiteral("with Studio() as ol:\n");
	code += QStringLiteral("    pat = ol.ensure_pattern(%1)\n").arg(pyQuote(patName));

	int capturedRows = 0;
	for (Track* trk : ps->tracks())
	{
		auto* it = dynamic_cast<InstrumentTrack*>(trk);
		if (!it || curPat < 0 || curPat >= it->numOfClips()) { continue; }
		auto* mc = dynamic_cast<MidiClip*>(it->getClip(curPat));
		if (!mc) { continue; }

		if (mc->isCodeMode())
		{
			const auto& cfg = mc->codeConfig();
			const QString rateStr = MidiFxChain::patternRateNames().value(cfg.patternRate, QStringLiteral("1 bar"));
			const QString rootStr = MidiFxChain::noteRootNames().value(cfg.patternRoot, QStringLiteral("C"));
			QString scaleStr = MidiFxChain::patternScaleNames().value(cfg.patternScale, QStringLiteral("Minor"));
			const bool isDrumPreset = (cfg.patternScale >= 13 && cfg.patternRoot == 0 && cfg.patternBaseOctave == 2);

			QString line = QStringLiteral("    pat.code(%1, %2").arg(pyQuote(it->name()), pyQuote(cfg.patternNotes));
			if (isDrumPreset)
			{
				line += QStringLiteral(", scale='drums'");
			}
			else
			{
				line += QStringLiteral(", root=%1, scale=%2, base_oct=%3")
					.arg(pyQuote(rootStr), pyQuote(scaleStr)).arg(cfg.patternBaseOctave);
			}
			line += QStringLiteral(", rate=%1").arg(pyQuote(rateStr));
			if (!cfg.patternDur.trimmed().isEmpty() && cfg.patternDur.trimmed() != QLatin1String("1"))
			{
				line += QStringLiteral(", dur=%1").arg(pyQuote(cfg.patternDur));
			}
			if (!cfg.patternOct.trimmed().isEmpty() && cfg.patternOct.trimmed() != QLatin1String("0"))
			{
				line += QStringLiteral(", oct=%1").arg(pyQuote(cfg.patternOct));
			}
			if (!cfg.patternVel.trimmed().isEmpty() && cfg.patternVel.trimmed() != QLatin1String("100"))
			{
				line += QStringLiteral(", vel=%1").arg(pyQuote(cfg.patternVel));
			}
			if (std::abs(cfg.patternGate - 80.0f) > 0.5f)
			{
				line += QStringLiteral(", gate=%1").arg(static_cast<int>(std::lround(cfg.patternGate)));
			}
			if (cfg.patternSwing > 0.5f)
			{
				line += QStringLiteral(", swing=%1").arg(static_cast<int>(std::lround(cfg.patternSwing)));
			}
			line += QStringLiteral(")\n");
			code += line;
			++capturedRows;
		}
		else if (mc->type() == MidiClip::Type::BeatClip && !mc->notes().empty())
		{
			const QString ascii = mc->toAsciiPattern(false);
			code += QStringLiteral("    pat.set_steps(%1, %2)\n").arg(pyQuote(it->name()), pyQuote(ascii));
			++capturedRows;
		}
	}

	if (capturedRows == 0)
	{
		code += QStringLiteral("    # No active </> or step rows found in this pattern yet\n");
	}
	code += QStringLiteral("    pat.queue(quantize='1 bar')\n");
	code += QStringLiteral("    print('Applied snapshot:', %1)\n").arg(pyQuote(patName));

	const QString scriptName = tr("Capture: %1").arg(patName);
	ProjectScript script;
	script.name = scriptName;
	script.role = ScriptRole::LivePattern;
	script.code = code;
	script.pinned = false;
	const QString newId = m_store->addScript(script);
	if (!newId.isEmpty())
	{
		rebuildScriptList();
		for (int i = 0; i < m_scriptList->count(); ++i)
		{
			if (m_scriptList->item(i)->data(Qt::UserRole).toString() == newId)
			{
				m_scriptList->setCurrentRow(i);
				break;
			}
		}
		appendConsole(tr("Captured %1 row(s) from '%2' into script '%3'.\n")
			.arg(capturedRows).arg(patName, scriptName), false);
	}
	return newId;
}

} // namespace lmms::gui
