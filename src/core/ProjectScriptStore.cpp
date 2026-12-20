/*
 * ProjectScriptStore.cpp - Project-level multi-script storage with XML serialization and trust gate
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

#include "ProjectScriptStore.h"

#include <algorithm>

#include <QCryptographicHash>
#include <QUuid>

namespace lmms
{

ProjectScriptStore::ProjectScriptStore(QObject* parent)
	: QObject(parent)
{
}

const ProjectScript* ProjectScriptStore::findById(const QString& id) const
{
	auto it = std::find_if(m_scripts.begin(), m_scripts.end(),
		[&](const ProjectScript& s) { return s.id == id; });
	return it != m_scripts.end() ? &(*it) : nullptr;
}

const ProjectScript* ProjectScriptStore::findByName(const QString& name) const
{
	auto it = std::find_if(m_scripts.begin(), m_scripts.end(),
		[&](const ProjectScript& s) { return s.name.compare(name, Qt::CaseInsensitive) == 0; });
	return it != m_scripts.end() ? &(*it) : nullptr;
}

QString ProjectScriptStore::addScript(const ProjectScript& script)
{
	ProjectScript copy = script;
	if (copy.id.isEmpty())
	{
		copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	}
	if (copy.name.trimmed().isEmpty())
	{
		copy.name = QStringLiteral("Script %1").arg(m_scripts.size() + 1);
	}
	m_scripts.push_back(std::move(copy));
	emit scriptsChanged();
	return m_scripts.back().id;
}

bool ProjectScriptStore::updateScript(const ProjectScript& script)
{
	for (auto& s : m_scripts)
	{
		if (s.id == script.id)
		{
			s.name = script.name.trimmed().isEmpty() ? s.name : script.name;
			s.code = script.code;
			s.role = script.role;
			s.pinned = script.pinned;
			s.timeoutMs = std::max(0, script.timeoutMs);
			emit scriptsChanged();
			return true;
		}
	}
	return false;
}

bool ProjectScriptStore::removeScript(const QString& id)
{
	const auto oldSize = m_scripts.size();
	std::erase_if(m_scripts, [&](const ProjectScript& s) { return s.id == id; });
	if (m_scripts.size() != oldSize)
	{
		emit scriptsChanged();
		return true;
	}
	return false;
}

QString ProjectScriptStore::duplicateScript(const QString& id)
{
	const ProjectScript* src = findById(id);
	if (!src) { return {}; }

	ProjectScript copy = *src;
	copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	copy.name = src->name + QStringLiteral(" (Copy)");
	return addScript(copy);
}

void ProjectScriptStore::clear()
{
	const bool hadScripts = !m_scripts.empty();
	const bool wasTrusted = m_trusted;
	m_scripts.clear();
	m_trusted = true;
	if (hadScripts) { emit scriptsChanged(); }
	if (!wasTrusted) { emit trustChanged(true); }
}

void ProjectScriptStore::setTrusted(bool trusted)
{
	if (m_trusted == trusted) { return; }
	m_trusted = trusted;
	emit trustChanged(m_trusted);
}

QString ProjectScriptStore::scriptsFingerprint() const
{
	QCryptographicHash hash(QCryptographicHash::Sha256);
	const QByteArray nul(1, '\0');
	for (const auto& s : m_scripts)
	{
		hash.addData(s.name.toUtf8());
		hash.addData(nul);
		hash.addData(roleToString(s.role).toUtf8());
		hash.addData(nul);
		hash.addData(s.code.toUtf8());
		hash.addData(nul);
	}
	return QString::fromLatin1(hash.result().toHex());
}

void ProjectScriptStore::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (m_scripts.empty()) { return; }

	QDomElement root = doc.createElement(QStringLiteral("scripts"));
	for (const auto& s : m_scripts)
	{
		QDomElement elem = doc.createElement(QStringLiteral("script"));
		elem.setAttribute(QStringLiteral("id"), s.id);
		elem.setAttribute(QStringLiteral("name"), s.name);
		elem.setAttribute(QStringLiteral("role"), roleToString(s.role));
		elem.setAttribute(QStringLiteral("pinned"), s.pinned ? 1 : 0);
		elem.setAttribute(QStringLiteral("timeout_ms"), s.timeoutMs);
		elem.appendChild(doc.createTextNode(s.code));
		root.appendChild(elem);
	}
	parent.appendChild(root);
}

void ProjectScriptStore::loadSettings(const QDomElement& scriptsElem)
{
	m_scripts.clear();
	QDomNode node = scriptsElem.firstChild();
	while (!node.isNull())
	{
		if (node.isElement() && node.nodeName() == QLatin1String("script"))
		{
			const QDomElement e = node.toElement();
			ProjectScript s;
			s.id = e.attribute(QStringLiteral("id"));
			if (s.id.isEmpty())
			{
				s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
			}
			s.name = e.attribute(QStringLiteral("name"), QStringLiteral("Script"));
			s.role = roleFromString(e.attribute(QStringLiteral("role")));
			s.pinned = (e.attribute(QStringLiteral("pinned"), QStringLiteral("0")).toInt() != 0);
			s.timeoutMs = std::max(0, e.attribute(QStringLiteral("timeout_ms"), QStringLiteral("10000")).toInt());
			s.code = e.text();
			m_scripts.push_back(std::move(s));
		}
		node = node.nextSibling();
	}

	// Security: any project loaded from disk containing scripts starts untrusted
	// until the user explicitly reviews and trusts it.
	m_trusted = m_scripts.empty();
	emit scriptsChanged();
	emit trustChanged(m_trusted);
}

QString ProjectScriptStore::roleToString(ScriptRole role)
{
	switch (role)
	{
		case ScriptRole::Setup: return QStringLiteral("setup");
		case ScriptRole::LivePattern: return QStringLiteral("live_pattern");
		case ScriptRole::Macro: return QStringLiteral("macro");
		case ScriptRole::Utility: return QStringLiteral("utility");
	}
	return QStringLiteral("live_pattern");
}

ScriptRole ProjectScriptStore::roleFromString(const QString& str)
{
	const QString lower = str.trimmed().toLower();
	if (lower == QLatin1String("setup")) { return ScriptRole::Setup; }
	if (lower == QLatin1String("macro")) { return ScriptRole::Macro; }
	if (lower == QLatin1String("utility")) { return ScriptRole::Utility; }
	return ScriptRole::LivePattern;
}

QString ProjectScriptStore::roleBadge(ScriptRole role)
{
	switch (role)
	{
		case ScriptRole::Setup: return QStringLiteral("Setup");
		case ScriptRole::LivePattern: return QStringLiteral("Live");
		case ScriptRole::Macro: return QStringLiteral("Macro");
		case ScriptRole::Utility: return QStringLiteral("Util");
	}
	return QStringLiteral("Live");
}

QString ProjectScriptStore::roleDisplayName(ScriptRole role)
{
	switch (role)
	{
		case ScriptRole::Setup: return QStringLiteral("Setup / Scaffold");
		case ScriptRole::LivePattern: return QStringLiteral("Live Pattern");
		case ScriptRole::Macro: return QStringLiteral("One-Shot Macro");
		case ScriptRole::Utility: return QStringLiteral("Mix / Utility");
	}
	return QStringLiteral("Live Pattern");
}

QString ProjectScriptStore::defaultStarterCode(ScriptRole role)
{
	switch (role)
	{
		case ScriptRole::Setup:
			return QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    ol.bpm = 138\n"
				"    print('Connected:', ol.state())\n");
		case ScriptRole::Macro:
			return QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"# One-shot performance macro (pin to trigger live with 1 click)\n"
				"with Studio() as ol:\n"
				"    print('Triggered macro at', ol.bpm, 'BPM')\n");
		case ScriptRole::Utility:
			return QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    for ch in ol.mixer():\n"
				"        print(ch)\n");
		case ScriptRole::LivePattern:
		default:
			return QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"# Edit and press Ctrl+Enter to evaluate (single Undo step)\n"
				"with Studio() as ol:\n"
				"    pat = ol.ensure_pattern('Main')\n"
				"    # pat.code('Drums', 'bd ~ sd ~ | hh*8?', scale='drums', rate='1 bar')\n"
				"    # pat.code('Lead', '0 2 4 <7 5>', root='C', scale='minor', rate='1 bar')\n"
				"    print('Live pattern ready, BPM =', ol.bpm)\n");
	}
}

const std::vector<ScriptTemplate>& ProjectScriptStore::builtinTemplates()
{
	static const std::vector<ScriptTemplate> kTemplates = {
		// ---- Live Rig Setup Templates (Pattern Editor, loop-ready!) ----
		{
			QStringLiteral("Live Rigs"),
			QStringLiteral("Live-Code Rig (DrumRack + WaveForge)"),
			QStringLiteral("Unified </> mini-notation rig: DrumRack parallel layers, WaveForge bass & lead, Intro & Drop scenes"),
			ScriptRole::Setup,
			false,
			QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"# Unified </> Live-Code Rig — every row is editable inline in the Pattern Editor\n"
				"with Studio() as ol:\n"
				"    ol.bpm = 128\n"
				"    ol.ensure_track('Drums', 'drumrack', target='pattern')\n"
				"    ol.ensure_track('Bass', 'waveforge', target='pattern')\n"
				"    ol.ensure_track('Lead', 'waveforge', target='pattern')\n"
				"    ol.ensure_effect('lomm', channel='Master')\n"
				"\n"
				"    intro = ol.ensure_pattern('Intro')\n"
				"    intro.code('Drums', 'bd ~ [~ bd?] ~ | [~ hh]*4 | ~ ~ cp?0.6 ~', scale='drums', rate='1 bar')\n"
				"    intro.code('Bass', '0 ~ 0 <3 4>/2', root='F', scale='minor', base_oct=2, rate='1 bar', gate=65)\n"
				"    intro.code('Lead', '0 ~ 4 <7 5> | ~ 2? ~ 4\\'?', root='F', scale='minor', base_oct=4, rate='1 bar', gate=75)\n"
				"\n"
				"    drop = ol.ensure_pattern('Drop')\n"
				"    drop.code('Drums', 'bd ~ sd [~ bd] | hh*8?0.85 | ~ ~ cp ~ | ~ ~ ~ oh?0.4', scale='drums', rate='1 bar', swing=18)\n"
				"    drop.code('Bass', '0 [0 0] <3 4> [5 2]', root='F', scale='phrygian_dom', base_oct=2, rate='1 bar', gate=55)\n"
				"    drop.code('Lead', '0(5,8) <4 7> [2 5] <0\\' 4>', root='F', scale='phrygian_dom', base_oct=4, rate='1 bar', gate=60)\n"
				"\n"
				"    intro.queue(quantize='now', play=True)\n"
				"    print('Live-Code Rig playing Intro! Edit any </> row live or click Drop in PATTERNS bar.')\n")
		},
		{
			QStringLiteral("Live Rigs"),
			QStringLiteral("Psytrance Live Rig"),
			QStringLiteral("Idempotent 138 BPM Pattern Editor rig: Kick, Rolling Bass, Acid 303, Pad + Intro & Drop patterns"),
			ScriptRole::Setup,
			false,
			QStringLiteral(
				"from openloops import Studio, scale, euclid\n"
				"\n"
				"# Idempotent Psytrance Live Rig (Pattern Editor) — loads real .xpf presets\n"
				"with Studio() as ol:\n"
				"    ol.bpm = 138\n"
				"    ol.ensure_track('Kick', 'tripleoscillator', preset='Drums_HardKick', target='pattern')\n"
				"    ol.ensure_track('Rolling Bass', 'tripleoscillator', preset='DirtyReece', target='pattern')\n"
				"    ol.ensure_track('Acid 303', 'lb302', target='pattern')\n"
				"    ol.ensure_track('Psy Pad', 'tripleoscillator', preset='AnalogDreamz', target='pattern')\n"
				"    ol.ensure_effect('lomm', channel='Master')\n"
				"\n"
				"    intro = ol.ensure_pattern('Intro')\n"
				"    intro.set_steps('Kick', 'x...x...x...x...', notes='C3')\n"
				"    intro.set_steps('Rolling Bass', '.xxx.xxx.xxx.xxx', notes=['F1', 'F1', 'F1'], gate=0.55)\n"
				"    intro.set_steps('Psy Pad', 'x...............', notes=['F3', 'C4'], gate=0.95)\n"
				"\n"
				"    drop = ol.ensure_pattern('Drop')\n"
				"    drop.set_steps('Kick', 'X...x...X...x...', notes='C3')\n"
				"    drop.set_steps('Rolling Bass', '.xxx.xxx.xxx.xxx', notes=['F1', 'F1', 'F1'], gate=0.55)\n"
				"    drop.set_notes('Acid 303', scale('F2', 'phrygian_dom'), steps=euclid(7, 16), gate=0.45)\n"
				"    drop.set_steps('Psy Pad', 'x.......x.......', notes=['F3', 'Gb3'], gate=0.9)\n"
				"\n"
				"    intro.queue(quantize='now', play=True)\n"
				"    print('Psytrance Rig playing Intro! Click Drop in PATTERNS bar to transition.')\n")
		},
		{
			QStringLiteral("Live Rigs"),
			QStringLiteral("Techno / Acid Rig"),
			QStringLiteral("Idempotent 132 BPM Pattern Editor rig: Kick, Sub, Acid Lead + Groove A & Groove B patterns"),
			ScriptRole::Setup,
			false,
			QStringLiteral(
				"from openloops import Studio, scale, euclid\n"
				"\n"
				"with Studio() as ol:\n"
				"    ol.bpm = 132\n"
				"    ol.ensure_track('Kick', 'tripleoscillator', preset='Drums_HardKick', target='pattern')\n"
				"    ol.ensure_track('Sub Bass', 'tripleoscillator', preset='DistortedPMBass', target='pattern')\n"
				"    ol.ensure_track('Acid Lead', 'tripleoscillator', preset='FatTB303Arp', target='pattern')\n"
				"    ol.ensure_effect('lomm', channel='Master')\n"
				"\n"
				"    ga = ol.ensure_pattern('Groove A')\n"
				"    ga.set_steps('Kick', 'X...x...X...x...', notes='C3')\n"
				"    ga.set_notes('Sub Bass', ['D1', 'D1', 'F1', 'C1'], steps='..x...x...x...x.', gate=0.7)\n"
				"\n"
				"    gb = ol.ensure_pattern('Groove B')\n"
				"    gb.set_steps('Kick', 'X...x...X...x.x.', notes='C3')\n"
				"    gb.set_notes('Sub Bass', ['D1', 'D1', 'F1', 'C1'], steps='..x...x...x...x.', gate=0.7)\n"
				"    gb.set_notes('Acid Lead', scale('D3', 'minor'), steps=euclid(9, 16), gate=0.4)\n"
				"\n"
				"    ga.queue(quantize='now', play=True)\n"
				"    print('Techno Rig playing Groove A at', ol.bpm, 'BPM')\n")
		},
		{
			QStringLiteral("Live Rigs"),
			QStringLiteral("Lo-Fi / Ambient Rig"),
			QStringLiteral("Idempotent 84 BPM Pattern Editor chill rig with Verse & Chorus patterns"),
			ScriptRole::Setup,
			false,
			QStringLiteral(
				"from openloops import Studio, chord\n"
				"\n"
				"with Studio() as ol:\n"
				"    ol.bpm = 84\n"
				"    ol.ensure_track('Chords', 'tripleoscillator', preset='CryingPads', target='pattern')\n"
				"    ol.ensure_track('Warm Bass', 'tripleoscillator', preset='BlandModBass', target='pattern')\n"
				"    ol.ensure_track('Soft Kick', 'tripleoscillator', preset='Drums_Kick', target='pattern')\n"
				"\n"
				"    verse = ol.ensure_pattern('Verse')\n"
				"    verse.set_notes('Chords', [chord('D3', 'min7'), chord('G3', 'dom7')], steps='x.......x.......', gate=0.92, volume=80)\n"
				"    verse.set_notes('Warm Bass', ['D2', 'A1', 'G1'], steps='x.......x.....x.', gate=0.8, volume=90)\n"
				"\n"
				"    chorus = ol.ensure_pattern('Chorus')\n"
				"    chorus.set_notes('Chords', [chord('F3', 'maj7'), chord('E3', 'min7')], steps='x.......x.......', gate=0.92, volume=85)\n"
				"    chorus.set_notes('Warm Bass', ['F2', 'C2', 'E2', 'G1'], steps='x...x...x...x...', gate=0.75, volume=95)\n"
				"    chorus.set_steps('Soft Kick', 'x.....x...x.....', notes='C3', volume=85)\n"
				"\n"
				"    verse.queue(quantize='now', play=True)\n"
				"    print('Lo-Fi Rig playing Verse at', ol.bpm, 'BPM')\n")
		},

		// ---- Live Pattern Templates ----
		{
			QStringLiteral("Live Patterns"),
			QStringLiteral("Live-Code Breakbeat + Acid Mutation"),
			QStringLiteral("Mutates DrumRack & Lead </> mini-notation rows in the active pattern (bar-quantized when playing)"),
			ScriptRole::LivePattern,
			false,
			QStringLiteral(
				"import random\n"
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    cur = ol.state().get('current_pattern', 0)\n"
				"    breaks = [\n"
				"        'bd ~ sd [~ bd] | hh*8?0.85 | ~ ~ cp?0.5 ~',\n"
				"        'bd [~ bd] sd ~ | [hh hh oh?0.4 hh]*2 | ~ ~ ~ [sd?0.6 sd?0.3]',\n"
				"        'bd(3,8) | ~ sd ~ sd | hh*16?0.65',\n"
				"    ]\n"
				"    riffs = [\n"
				"        '0 2 4 <7 5> [3 1] 0\\'?',\n"
				"        '0(5,8) <4 7>/2 [2 5?] <0\\' 3>',\n"
				"        '0 [~ 3] 4 <5 7> ~ [2 0`]',\n"
				"    ]\n"
				"    ol.set_pattern_code('Drums', random.choice(breaks), pattern=cur, queue=True)\n"
				"    ol.set_pattern_code('Lead', random.choice(riffs), pattern=cur, queue=True)\n"
				"    print('Mutated </> Live-Code rows in pattern', cur)\n")
		},
		{
			QStringLiteral("Live Patterns"),
			QStringLiteral("Queue Drop (Next 4 Bars)"),
			QStringLiteral("Ensures a 'Drop' pattern exists and queues it seamlessly on the next 4-bar boundary"),
			ScriptRole::LivePattern,
			false,
			QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    drop = ol.ensure_pattern('Drop')\n"
				"    res = drop.queue(quantize='4 bars', play=True)\n"
				"    print('Queued Drop:', res)\n")
		},
		{
			QStringLiteral("Live Patterns"),
			QStringLiteral("Euclidean Acid Mutation"),
			QStringLiteral("Replaces Acid 303 notes in the active pattern with a fresh Phrygian Dominant Euclidean groove"),
			ScriptRole::LivePattern,
			false,
			QStringLiteral(
				"import random\n"
				"from openloops import Studio, scale, euclid\n"
				"\n"
				"with Studio() as ol:\n"
				"    cur = ol.state().get('current_pattern', 0)\n"
				"    acid = ol.ensure_track('Acid 303', 'tripleoscillator', target='pattern', pattern=cur)\n"
				"    notes = scale('F2', 'phrygian_dom', octaves=2)\n"
				"    line = [random.choice(notes[:9]) for _ in range(8)]\n"
				"    acid.loop(line, steps=euclid(random.choice([5, 7, 9, 11]), 16), gate=0.42)\n"
				"    print(f'Mutated Acid 303 in pattern {cur}:', line)\n")
		},

		// ---- One-Shot Performance Macros (auto-pinned!) ----
		{
			QStringLiteral("Performance Macros"),
			QStringLiteral("Toggle Kick Mute"),
			QStringLiteral("Pinned live performance macro: mutes/unmutes the Kick pattern track on 1 click"),
			ScriptRole::Macro,
			true,
			QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    st = ol.state()\n"
				"    kick_muted = False\n"
				"    for t in st.get('pattern_tracks', []) + st.get('tracks', []):\n"
				"        if t.get('name', '').lower() == 'kick':\n"
				"            kick_muted = bool(t.get('muted', False))\n"
				"            break\n"
				"    ol.ensure_track('Kick', 'kicker', target='pattern').mix(muted=not kick_muted)\n"
				"    print('Kick muted ->', not kick_muted)\n")
		},
		{
			QStringLiteral("Performance Macros"),
			QStringLiteral("Add Filter LFO Mod"),
			QStringLiteral("Pinned macro: ensures a synced 1/2-bar LFO modulator on Acid 303 (idempotent)"),
			ScriptRole::Macro,
			true,
			QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    cur = ol.state().get('current_pattern', 0)\n"
				"    res = ol.ensure_modulator('Acid 303', 'lfo', name='Live Wobble', pattern=cur, rate='1/2', depth=0.6)\n"
				"    print('Modulator ready:', res.get('count'), 'active')\n")
		},

		// ---- Utility / Inspection Tools ----
		{
			QStringLiteral("Utilities"),
			QStringLiteral("Inspect Project & Mixer"),
			QStringLiteral("Prints current BPM, patterns, Pattern Editor tracks, Song tracks, and mixer channels"),
			ScriptRole::Utility,
			false,
			QStringLiteral(
				"from openloops import Studio\n"
				"\n"
				"with Studio() as ol:\n"
				"    st = ol.state()\n"
				"    print(f\"BPM: {st.get('bpm')} | Playing: {st.get('is_playing')}\")\n"
				"    print('Patterns:', [(p['index'], p['name'], 'ACTIVE' if p['active'] else '') for p in ol.list_patterns()])\n"
				"    print('Pattern Tracks:', [t.get('name') for t in st.get('pattern_tracks', [])])\n"
				"    print('Song Tracks:', [t.get('name') for t in st.get('tracks', [])])\n"
				"    print('Mixer:', [(c.get('index'), c.get('name')) for c in ol.mixer()])\n")
		},
	};
	return kTemplates;
}

} // namespace lmms
