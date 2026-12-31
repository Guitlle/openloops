/*
 * CommandPalette.cpp - Quick fuzzy command & plugin launcher (Ctrl+K)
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

#include "CommandPalette.h"

#include "AudioEngine.h"
#include "ClapManager.h"
#include "Vst3Manager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerView.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "Song.h"
#include "Track.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace lmms::gui
{

namespace
{

void addNativeInstrumentTrack(const QString& pluginName, const QString& displayName)
{
	auto* song = Engine::getSong();
	if (!song) { return; }

	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
	if (!track) { return; }
	track->loadInstrument(pluginName);
	if (!displayName.isEmpty())
	{
		track->setName(displayName);
	}
	if (auto* gui = getGUI(); gui && gui->mainWindow())
	{
		gui->mainWindow()->toggleSongEditorWin(true);
	}
}

void addClapInstrumentTrack(const QString& clapId, const QString& displayName)
{
	auto* song = Engine::getSong();
	if (!song) { return; }

	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
	if (!track) { return; }

	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.name = clapId;
	key.attributes[QStringLiteral("id")] = clapId;
	track->loadInstrument(QStringLiteral("clapinstrument"), &key, false);
	if (!displayName.isEmpty())
	{
		track->setName(displayName);
	}
	if (auto* gui = getGUI(); gui && gui->mainWindow())
	{
		gui->mainWindow()->toggleSongEditorWin(true);
	}
}

MixerChannel* activeMixerChannel()
{
	auto* mixer = Engine::mixer();
	if (!mixer) { return nullptr; }
	if (auto* gui = getGUI(); gui && gui->mixerView() && gui->mixerView()->currentMixerChannel())
	{
		const int idx = gui->mixerView()->currentMixerChannel()->channelIndex();
		if (idx >= 0 && idx < mixer->numChannels())
		{
			return mixer->mixerChannel(idx);
		}
	}
	return mixer->mixerChannel(0);
}

void appendNativeEffectToActiveChannel(const QString& pluginName)
{
	auto* ch = activeMixerChannel();
	if (!ch) { return; }

	auto* fx = Effect::instantiate(pluginName, &ch->m_fxChain, nullptr);
	if (fx && fx->isOkay())
	{
		ch->m_fxChain.appendEffect(fx);
		if (auto* mixer = Engine::mixer())
		{
			mixer->recalculateLatencyCompensation();
		}
	}
	else
	{
		delete fx;
	}
}

void appendClapEffectToActiveChannel(const QString& clapId)
{
	auto* ch = activeMixerChannel();
	if (!ch) { return; }

	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.name = clapId;
	key.attributes[QStringLiteral("id")] = clapId;
	auto* fx = Effect::instantiate(QStringLiteral("clapeffect"), &ch->m_fxChain, &key);
	if (fx && fx->isOkay())
	{
		ch->m_fxChain.appendEffect(fx);
		if (auto* mixer = Engine::mixer())
		{
			mixer->recalculateLatencyCompensation();
		}
	}
	else
	{
		delete fx;
	}
}

void addVst3InstrumentTrack(const QString& vst3Id, const QString& displayName)
{
	auto* song = Engine::getSong();
	if (!song) { return; }

	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
	if (!track) { return; }

	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.name = vst3Id;
	key.attributes[QStringLiteral("id")] = vst3Id;
	track->loadInstrument(QStringLiteral("vst3instrument"), &key, false);
	if (!displayName.isEmpty())
	{
		track->setName(displayName);
	}
	if (auto* gui = getGUI(); gui && gui->mainWindow())
	{
		gui->mainWindow()->toggleSongEditorWin(true);
	}
}

void appendVst3EffectToActiveChannel(const QString& vst3Id)
{
	auto* ch = activeMixerChannel();
	if (!ch) { return; }

	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.name = vst3Id;
	key.attributes[QStringLiteral("id")] = vst3Id;
	auto* fx = Effect::instantiate(QStringLiteral("vst3effect"), &ch->m_fxChain, &key);
	if (fx && fx->isOkay())
	{
		ch->m_fxChain.appendEffect(fx);
		if (auto* mixer = Engine::mixer())
		{
			mixer->recalculateLatencyCompensation();
		}
	}
	else
	{
		delete fx;
	}
}

} // namespace

CommandPalette::CommandPalette(QWidget* parent)
	: QDialog(parent, Qt::Popup | Qt::FramelessWindowHint)
{
	setObjectName(QStringLiteral("openloopsCommandPalette"));
	setFixedSize(560, 420);
	setStyleSheet(QStringLiteral(
		"QDialog#openloopsCommandPalette {"
		"  background-color: #141922;"
		"  border: 1px solid #38BDF8;"
		"  border-radius: 8px;"
		"}"
		"QLineEdit {"
		"  background-color: #0F131A;"
		"  color: #F8FAFC;"
		"  border: 1px solid #2A3548;"
		"  border-radius: 6px;"
		"  padding: 8px 12px;"
		"  font-size: 13px;"
		"}"
		"QLineEdit:focus {"
		"  border-color: #38BDF8;"
		"}"
		"QListWidget {"
		"  background-color: #141922;"
		"  border: none;"
		"  outline: none;"
		"  color: #E2E8F0;"
		"}"
		"QListWidget::item {"
		"  padding: 6px 8px;"
		"  border-radius: 5px;"
		"  margin: 1px 0px;"
		"}"
		"QListWidget::item:selected {"
		"  background-color: #1E2D42;"
		"  color: #FFFFFF;"
		"}"
		"QListWidget::item:hover {"
		"  background-color: #1B2434;"
		"}"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 10);
	root->setSpacing(8);

	m_searchEdit = new QLineEdit(this);
	m_searchEdit->setPlaceholderText(tr("Type a plugin, layout, tool, or action... (e.g. drumrack, lofi, arrange, mixer)"));
	m_searchEdit->setClearButtonEnabled(true);
	m_searchEdit->installEventFilter(this);
	connect(m_searchEdit, &QLineEdit::textChanged, this, &CommandPalette::onQueryChanged);
	root->addWidget(m_searchEdit);

	m_listWidget = new QListWidget(this);
	m_listWidget->setUniformItemSizes(true);
	m_listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	connect(m_listWidget, &QListWidget::itemClicked, this, &CommandPalette::onItemActivated);
	root->addWidget(m_listWidget, 1);

	m_statusLabel = new QLabel(this);
	m_statusLabel->setStyleSheet(QStringLiteral("color: #64748B; font-size: 10px; padding: 0 2px;"));
	root->addWidget(m_statusLabel);
}

int CommandPalette::fuzzyMatchScore(const QString& query, const QString& text)
{
	const QString q = query.trimmed().toLower();
	if (q.isEmpty()) { return 1; }

	const QString t = text.toLower();
	if (t == q) { return 1000; }
	if (t.startsWith(q)) { return 700 - std::min(200, static_cast<int>(t.size() - q.size())); }

	const int subPos = t.indexOf(q);
	if (subPos >= 0)
	{
		const bool wordStart = (subPos == 0) || !t[subPos - 1].isLetterOrNumber();
		return (wordStart ? 520 : 360) - std::min(150, subPos * 2);
	}

	// Subsequence match with word-boundary and adjacency bonuses
	int qi = 0;
	int score = 0;
	int consecutive = 0;
	for (int ti = 0; ti < t.size() && qi < q.size(); ++ti)
	{
		if (t[ti] == q[qi])
		{
			score += 12;
			if (ti == 0 || !t[ti - 1].isLetterOrNumber())
			{
				score += 18;
			}
			score += consecutive * 10;
			++consecutive;
			++qi;
		}
		else
		{
			consecutive = 0;
		}
	}

	if (qi < q.size())
	{
		return -1;
	}
	return score - std::min(80, static_cast<int>(t.size() - q.size()));
}

QColor CommandPalette::categoryColor(const QString& category)
{
	if (category == QLatin1String("INSTRUMENT")) { return QColor(245, 158, 11); }  // amber
	if (category == QLatin1String("FX -> MIXER")) { return QColor(56, 189, 248); } // sky cyan
	if (category == QLatin1String("CLAP")) { return QColor(168, 85, 247); }        // purple
	if (category == QLatin1String("VST3")) { return QColor(20, 184, 166); }        // teal
	if (category == QLatin1String("LAYOUT")) { return QColor(16, 185, 129); }      // emerald
	if (category == QLatin1String("TOOL")) { return QColor(244, 63, 94); }         // rose
	if (category == QLatin1String("VIEW")) { return QColor(99, 102, 241); }        // indigo
	return QColor(148, 163, 184);                                                   // slate
}

void CommandPalette::rebuildDefaultItems()
{
	std::vector<CommandPaletteItem> items;
	auto* gui = getGUI();
	auto* mw = gui ? gui->mainWindow() : nullptr;

	// 1. Workspace Layout Presets
	if (mw)
	{
		items.push_back({
			QStringLiteral("layout.arrange"),
			tr("Layout: Arrange (Song + Mixer)"),
			tr("Tile Song Editor above Mixer"),
			QStringLiteral("LAYOUT"),
			QStringLiteral("Alt+1"),
			[mw]() { mw->applyWorkspaceLayout(MainWindow::WorkspaceLayout::Arrange); }
		});
		items.push_back({
			QStringLiteral("layout.compose"),
			tr("Layout: Compose (Song + Piano Roll)"),
			tr("Split Song Editor left and Piano Roll right"),
			QStringLiteral("LAYOUT"),
			QStringLiteral("Alt+2"),
			[mw]() { mw->applyWorkspaceLayout(MainWindow::WorkspaceLayout::Compose); }
		});
		items.push_back({
			QStringLiteral("layout.beat"),
			tr("Layout: Beat (Pattern + Mixer)"),
			tr("Tile Pattern Editor above Mixer"),
			QStringLiteral("LAYOUT"),
			QStringLiteral("Alt+3"),
			[mw]() { mw->applyWorkspaceLayout(MainWindow::WorkspaceLayout::Beat); }
		});
		items.push_back({
			QStringLiteral("layout.mix"),
			tr("Layout: Mix (Compact Song + Full Mixer)"),
			tr("Maximize Mixer height below compact Song timeline"),
			QStringLiteral("LAYOUT"),
			QStringLiteral("Alt+4"),
			[mw]() { mw->applyWorkspaceLayout(MainWindow::WorkspaceLayout::Mix); }
		});
		items.push_back({
			QStringLiteral("layout.reset"),
			tr("Layout: Reset Workspace Layout"),
			tr("Restore default Arrange docked split layout and clear saved dock arrangement"),
			QStringLiteral("LAYOUT"),
			QString(),
			[mw]() { mw->resetWorkspaceLayout(); }
		});
		items.push_back({
			QStringLiteral("layout.toggle_docked"),
			mw->isDockedWorkspace()
				? tr("Workspace Mode: Switch to Classic Floating MDI")
				: tr("Workspace Mode: Switch to Docked & Tabbed Panels"),
			tr("Toggle between dockable split/tabbed panels and classic MDI windows"),
			QStringLiteral("LAYOUT"),
			QString(),
			[mw]() { mw->setDockedWorkspace(!mw->isDockedWorkspace()); }
		});
	}

	// 2. OpenLoops Studio Tools
	if (mw)
	{
		items.push_back({
			QStringLiteral("tool.groove"),
			tr("Open Rhythm & Groove Designer"),
			tr("2D X/Y Feel Pad rhythm generator & starter drum kits"),
			QStringLiteral("TOOL"),
			QStringLiteral("Ctrl+Shift+G"),
			[mw]() { mw->showGrooveDesigner(); }
		});
		items.push_back({
			QStringLiteral("tool.tonnetz"),
			tr("Tonnetz Explorer (Live Ambient & </>)"),
			tr("Interactive Euler Tonnetz lattice for live legato ambient play, auto-walk & tz(...) loops"),
			QStringLiteral("TOOL"),
			QStringLiteral("Ctrl+Shift+T"),
			[mw]() { mw->showTonnetzExplorer(); }
		});
		items.push_back({
			QStringLiteral("tool.audiorec"),
			tr("Open Audio Recorder & Clip Editor"),
			tr("Live WAV recording, Count-In, On-Input trigger, WSOLA & Transient slicing"),
			QStringLiteral("TOOL"),
			QStringLiteral("Ctrl+Shift+R"),
			[mw]() { mw->showAudioTools(nullptr); }
		});
		items.push_back({
			QStringLiteral("tool.content"),
			tr("Open Content & Plugin Manager"),
			tr("Install SoundFonts, CLAP plugins, and local packages"),
			QStringLiteral("TOOL"),
			QStringLiteral("Ctrl+Shift+P"),
			[mw]() { mw->showContentManager(); }
		});
	}

	// 3. Built-in Instruments
	if (auto* pf = getPluginFactory())
	{
		const auto instDescs = pf->descriptors(Plugin::Type::Instrument);
		for (const auto* desc : instDescs)
		{
			if (!desc || !desc->name) { continue; }
			const QString name = QString::fromLatin1(desc->name);
			if (name == QLatin1String("clapinstrument") || name == QLatin1String("vst3instrument") || name == QLatin1String("lv2instrument"))
			{
				continue;
			}
			const QString display = desc->displayName ? QString::fromUtf8(desc->displayName) : name;
			const QString subtitle = desc->description ? QString::fromUtf8(desc->description) : tr("Add instrument track");
			items.push_back({
				QStringLiteral("inst.") + name,
				tr("Add Instrument: %1").arg(display),
				subtitle,
				QStringLiteral("INSTRUMENT"),
				QString(),
				[name, display]() { addNativeInstrumentTrack(name, display); }
			});
		}

		// 4. Built-in Effects (insert onto active Mixer Channel)
		QString targetChName = tr("Master");
		if (auto* ch = activeMixerChannel())
		{
			targetChName = ch->m_name;
		}
		const auto fxDescs = pf->descriptors(Plugin::Type::Effect);
		for (const auto* desc : fxDescs)
		{
			if (!desc || !desc->name) { continue; }
			const QString name = QString::fromLatin1(desc->name);
			if (name == QLatin1String("clapeffect") || name == QLatin1String("vst3effect") || name == QLatin1String("lv2effect"))
			{
				continue;
			}
			const QString display = desc->displayName ? QString::fromUtf8(desc->displayName) : name;
			const QString subtitle = tr("Insert on %1 — %2")
				.arg(targetChName, desc->description ? QString::fromUtf8(desc->description) : QString());
			items.push_back({
				QStringLiteral("fx.") + name,
				tr("Add Effect: %1").arg(display),
				subtitle,
				QStringLiteral("FX -> MIXER"),
				QString(),
				[name]() { appendNativeEffectToActiveChannel(name); }
			});
		}
	}

	// 5. Discovered CLAP Instruments & Effects
	if (auto* clapMgr = Engine::getClapManager())
	{
		for (const auto& [idStr, info] : clapMgr->plugins())
		{
			const QString clapId = QString::fromStdString(idStr);
			const QString display = QString::fromStdString(info.name);
			const QString vendor = QString::fromStdString(info.vendor);
			if (info.isInstrument())
			{
				items.push_back({
					QStringLiteral("clap.inst.") + clapId,
					tr("Add CLAP Instrument: %1").arg(display),
					vendor.isEmpty() ? clapId : QStringLiteral("%1 · %2").arg(vendor, clapId),
					QStringLiteral("CLAP"),
					QString(),
					[clapId, display]() { addClapInstrumentTrack(clapId, display); }
				});
			}
			else if (info.isEffect())
			{
				items.push_back({
					QStringLiteral("clap.fx.") + clapId,
					tr("Add CLAP Effect: %1").arg(display),
					vendor.isEmpty() ? clapId : QStringLiteral("%1 · %2").arg(vendor, clapId),
					QStringLiteral("CLAP"),
					QString(),
					[clapId]() { appendClapEffectToActiveChannel(clapId); }
				});
			}
		}
	}

	// 5b. Discovered VST3 Instruments & Effects
	if (auto* vst3Mgr = Engine::getVst3Manager())
	{
		for (const auto& [idStr, info] : vst3Mgr->plugins())
		{
			const QString vst3Id = QString::fromStdString(idStr);
			const QString display = QString::fromStdString(info.name);
			const QString vendor = QString::fromStdString(info.vendor);
			if (info.isInstrument())
			{
				items.push_back({
					QStringLiteral("vst3.inst.") + vst3Id,
					tr("Add VST3 Instrument: %1").arg(display),
					vendor.isEmpty() ? vst3Id : QStringLiteral("%1 · %2").arg(vendor, vst3Id),
					QStringLiteral("VST3"),
					QString(),
					[vst3Id, display]() { addVst3InstrumentTrack(vst3Id, display); }
				});
			}
			else if (info.isEffect())
			{
				items.push_back({
					QStringLiteral("vst3.fx.") + vst3Id,
					tr("Add VST3 Effect: %1").arg(display),
					vendor.isEmpty() ? vst3Id : QStringLiteral("%1 · %2").arg(vendor, vst3Id),
					QStringLiteral("VST3"),
					QString(),
					[vst3Id]() { appendVst3EffectToActiveChannel(vst3Id); }
				});
			}
		}
		items.push_back({
			QStringLiteral("vst3.rescan"),
			tr("Rescan VST3 Plugins (Clear Blacklist)"),
			tr("Re-scan Linux VST3 folders and retry any previously blacklisted bundles"),
			QStringLiteral("VST3"),
			QString(),
			[vst3Mgr]() { vst3Mgr->scanPlugins(true); }
		});
	}

	// 6. Editor Views & Session Actions
	if (mw)
	{
		items.push_back({QStringLiteral("view.song"), tr("Toggle Song Editor"), tr("Show or focus Song Editor"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+1"), [mw]() { mw->toggleSongEditorWin(); }});
		items.push_back({QStringLiteral("view.pattern"), tr("Toggle Pattern Editor"), tr("Show or focus Pattern Editor"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+2"), [mw]() { mw->togglePatternEditorWin(); }});
		items.push_back({QStringLiteral("view.piano"), tr("Toggle Piano Roll"), tr("Show or focus Piano Roll"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+3"), [mw]() { mw->togglePianoRollWin(); }});
		items.push_back({QStringLiteral("view.auto"), tr("Toggle Automation Editor"), tr("Show or focus Automation Editor"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+4"), [mw]() { mw->toggleAutomationEditorWin(); }});
		items.push_back({QStringLiteral("view.mixer"), tr("Toggle Mixer"), tr("Show or focus Mixer"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+5"), [mw]() { mw->toggleMixerWin(); }});
		items.push_back({QStringLiteral("view.ctrl"), tr("Toggle Controller Rack"), tr("Show or focus Controller Rack"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+6"), [mw]() { mw->toggleControllerRack(); }});
		items.push_back({QStringLiteral("view.notes"), tr("Toggle Project Notes"), tr("Show or focus Project Notes"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+7"), [mw]() { mw->toggleProjectNotesWin(); }});
		items.push_back({QStringLiteral("view.undo_history"), tr("Toggle Undo History"), tr("Show or focus Global 100-step Undo History"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+Shift+H"), [mw]() { mw->toggleUndoHistoryWin(); }});
		items.push_back({QStringLiteral("view.loop_deck"), tr("Toggle Loop Deck"), tr("Show or hide opt-in live Phase-Ring Loop Deck"), QStringLiteral("VIEW"), QStringLiteral("Ctrl+9"), [mw]() { mw->toggleLoopDeckWin(); }});
		items.push_back({QStringLiteral("edit.undo"), tr("Undo"), tr("Undo the last global action"), QStringLiteral("EDIT"), QStringLiteral("Ctrl+Z"), [mw]() { mw->undo(); }});
		items.push_back({QStringLiteral("edit.redo"), tr("Redo"), tr("Redo the last undone action"), QStringLiteral("EDIT"), QStringLiteral("Ctrl+Shift+Z"), [mw]() { mw->redo(); }});

		items.push_back({
			QStringLiteral("session.mixer_add"),
			tr("Add New Mixer Channel"),
			tr("Create a new channel in the Mixer"),
			QStringLiteral("SESSION"),
			QString(),
			[]() {
				if (auto* g = getGUI(); g && g->mixerView())
				{
					g->mixerView()->addNewChannel();
				}
				else if (auto* m = Engine::mixer())
				{
					m->createChannel();
				}
			}
		});
		items.push_back({
			QStringLiteral("session.play"),
			tr("Play / Pause Song"),
			tr("Toggle Song transport playback"),
			QStringLiteral("SESSION"),
			QStringLiteral("Space"),
			[]() {
				if (auto* s = Engine::getSong())
				{
					if (s->isPlaying()) { s->togglePause(); }
					else { s->playSong(); }
				}
			}
		});
		items.push_back({
			QStringLiteral("session.stop"),
			tr("Stop Playback"),
			tr("Stop Song transport"),
			QStringLiteral("SESSION"),
			QString(),
			[]() { if (auto* s = Engine::getSong()) { s->stop(); } }
		});
		items.push_back({
			QStringLiteral("session.metronome"),
			tr("Toggle Metronome"),
			tr("Enable or disable the unified metronome click (Song & Loop Deck)"),
			QStringLiteral("SESSION"),
			QString(),
			[mw]() { mw->toggleMetronome(); }
		});
		items.push_back({
			QStringLiteral("session.tuner"),
			tr("Chromatic Tuner"),
			tr("Open or hide the live Chromatic Tuner"),
			QStringLiteral("SESSION"),
			QStringLiteral("Ctrl+Shift+U"),
			[mw]() { mw->toggleChromaticTuner(); }
		});
		items.push_back({QStringLiteral("session.save"), tr("Save Project"), tr("Save current project"), QStringLiteral("SESSION"), QStringLiteral("Ctrl+S"), [mw]() { mw->saveProject(); }});
		items.push_back({QStringLiteral("session.new"), tr("New Project"), tr("Create a new empty project"), QStringLiteral("SESSION"), QStringLiteral("Ctrl+N"), [mw]() { mw->createNewProject(); }});
		items.push_back({QStringLiteral("session.settings"), tr("Open Settings"), tr("Configure audio, MIDI, paths, and theme"), QStringLiteral("SESSION"), QString(), [mw]() { mw->showSettingsDialog(); }});
	}

	setItems(std::move(items));
}

void CommandPalette::setItems(std::vector<CommandPaletteItem> items)
{
	m_allItems = std::move(items);
	applyFilter(m_searchEdit ? m_searchEdit->text() : QString());
}

void CommandPalette::applyFilter(const QString& query)
{
	struct Scored
	{
		size_t index;
		int score;
	};

	std::vector<Scored> matches;
	matches.reserve(m_allItems.size());

	for (size_t i = 0; i < m_allItems.size(); ++i)
	{
		const auto& it = m_allItems[i];
		const int titleScore = fuzzyMatchScore(query, it.title);
		const int idScore = fuzzyMatchScore(query, it.id);
		const int catScore = fuzzyMatchScore(query, it.category) / 2;
		const int subScore = fuzzyMatchScore(query, it.subtitle) / 3;
		const int best = std::max({titleScore, idScore, catScore, subScore});
		if (best > 0)
		{
			matches.push_back({i, best});
		}
	}

	if (!query.trimmed().isEmpty())
	{
		std::stable_sort(matches.begin(), matches.end(), [](const Scored& a, const Scored& b) {
			return a.score > b.score;
		});
	}

	m_filteredIndices.clear();
	m_listWidget->clear();

	const size_t maxShown = std::min<size_t>(matches.size(), 60);
	for (size_t k = 0; k < maxShown; ++k)
	{
		const size_t idx = matches[k].index;
		m_filteredIndices.push_back(idx);
		const auto& item = m_allItems[idx];

		auto* listItem = new QListWidgetItem(m_listWidget);
		listItem->setSizeHint(QSize(520, 40));

		auto* rowWidget = new QWidget(m_listWidget);
		auto* rowLayout = new QHBoxLayout(rowWidget);
		rowLayout->setContentsMargins(6, 3, 8, 3);
		rowLayout->setSpacing(10);

		const QColor c = categoryColor(item.category);
		auto* badge = new QLabel(item.category, rowWidget);
		badge->setFixedWidth(82);
		badge->setAlignment(Qt::AlignCenter);
		badge->setStyleSheet(QStringLiteral(
			"background-color: rgba(%1,%2,%3,38); color: rgb(%1,%2,%3);"
			"border: 1px solid rgba(%1,%2,%3,90); border-radius: 3px;"
			"font-size: 9px; font-weight: bold; padding: 2px 4px;")
			.arg(c.red()).arg(c.green()).arg(c.blue()));
		rowLayout->addWidget(badge);

		auto* textCol = new QVBoxLayout();
		textCol->setContentsMargins(0, 0, 0, 0);
		textCol->setSpacing(1);

		auto* titleLbl = new QLabel(item.title, rowWidget);
		titleLbl->setStyleSheet(QStringLiteral("color: #F1F5F9; font-size: 12px; font-weight: 600; background: transparent;"));
		textCol->addWidget(titleLbl);

		if (!item.subtitle.isEmpty())
		{
			auto* subLbl = new QLabel(item.subtitle, rowWidget);
			subLbl->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 10px; background: transparent;"));
			textCol->addWidget(subLbl);
		}
		rowLayout->addLayout(textCol, 1);

		if (!item.shortcut.isEmpty())
		{
			auto* scLbl = new QLabel(item.shortcut, rowWidget);
			scLbl->setStyleSheet(QStringLiteral(
				"color: #CBD5E1; background-color: #1E293B; border: 1px solid #334155;"
				"border-radius: 3px; font-size: 10px; padding: 1px 6px;"));
			rowLayout->addWidget(scLbl);
		}

		m_listWidget->addItem(listItem);
		m_listWidget->setItemWidget(listItem, rowWidget);
	}

	if (m_listWidget->count() > 0)
	{
		m_listWidget->setCurrentRow(0);
	}

	m_statusLabel->setText(tr("%1 of %2 commands · ↑/↓ navigate · Enter run · Esc close")
		.arg(m_filteredIndices.size())
		.arg(m_allItems.size()));
}

int CommandPalette::visibleItemCount() const
{
	return static_cast<int>(m_filteredIndices.size());
}

QString CommandPalette::visibleItemTitle(int row) const
{
	if (row < 0 || row >= static_cast<int>(m_filteredIndices.size()))
	{
		return QString();
	}
	return m_allItems[m_filteredIndices[static_cast<size_t>(row)]].title;
}

bool CommandPalette::executeRow(int row)
{
	if (row < 0 || row >= static_cast<int>(m_filteredIndices.size()))
	{
		return false;
	}
	auto action = m_allItems[m_filteredIndices[static_cast<size_t>(row)]].action;
	hide();
	if (action)
	{
		action();
	}
	return true;
}

void CommandPalette::openCentered()
{
	rebuildDefaultItems();
	m_searchEdit->clear();
	applyFilter(QString());

	if (auto* p = parentWidget())
	{
		const QPoint center = p->mapToGlobal(p->rect().center());
		move(center.x() - width() / 2, std::max(40, center.y() - height() / 2 - 60));
	}

	show();
	raise();
	activateWindow();
	m_searchEdit->setFocus(Qt::PopupFocusReason);
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_searchEdit && event->type() == QEvent::KeyPress)
	{
		auto* ke = static_cast<QKeyEvent*>(event);
		const int count = m_listWidget->count();
		if (ke->key() == Qt::Key_Down && count > 0)
		{
			m_listWidget->setCurrentRow((m_listWidget->currentRow() + 1) % count);
			return true;
		}
		if (ke->key() == Qt::Key_Up && count > 0)
		{
			m_listWidget->setCurrentRow((m_listWidget->currentRow() - 1 + count) % count);
			return true;
		}
		if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
		{
			executeSelected();
			return true;
		}
		if (ke->key() == Qt::Key_Escape)
		{
			hide();
			return true;
		}
	}
	return QDialog::eventFilter(watched, event);
}

void CommandPalette::onQueryChanged(const QString& text)
{
	applyFilter(text);
}

void CommandPalette::onItemActivated()
{
	if (!isVisible()) { return; }
	executeSelected();
}

void CommandPalette::executeSelected()
{
	executeRow(m_listWidget->currentRow());
}

} // namespace lmms::gui
