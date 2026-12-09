/*
 * GrooveGenerator.cpp - GarageBand-style deterministic rhythm & groove generator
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

#include "GrooveGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

#include <QDir>
#include <QFileInfo>

#include "ConfigManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternStore.h"
#include "Song.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

constexpr int kTicksPerBar = DefaultTicksPerBar; // 192
constexpr int kTicksPer16th = kTicksPerBar / 16; // 12
constexpr int kTicksPer32nd = kTicksPerBar / 32; // 6

struct StepSpec
{
	float threshold = 2.0f; //!< Fires when complexity >= threshold (>1.0 = never)
	float accent = 0.7f;    //!< Relative velocity multiplier (0.2..1.0)
};

struct StyleTemplate
{
	GrooveStyleInfo info;
	int primarySnareKey = GmDrumKey::Snare;
	std::array<StepSpec, 16> kick{};
	std::array<StepSpec, 16> snare{};
	std::array<StepSpec, 16> closedHat{};
	std::array<StepSpec, 16> openHat{};
	std::array<StepSpec, 16> perc{};
	bool trapHatRolls = false;
	bool crashOnDownbeat = false;
};

// Simple deterministic xorshift32 PRNG for reproducible seeded variations & humanization
struct Rng
{
	uint32_t state = 0x9E3779B9u;
	explicit Rng(uint32_t seed)
		: state(seed == 0 ? 0x9E3779B9u : (seed * 2654435761u))
	{}

	uint32_t nextU32()
	{
		uint32_t x = state;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		state = x;
		return x;
	}

	//! Uniform float in [-1.0, +1.0]
	float nextSigned()
	{
		return (static_cast<float>(nextU32() & 0xFFFFu) / 32767.5f) - 1.0f;
	}

	//! Uniform float in [0.0, 1.0)
	float nextUnit()
	{
		return static_cast<float>(nextU32() & 0xFFFFu) / 65536.0f;
	}
};

const StyleTemplate& getTemplate(GrooveStyle style)
{
	static const StyleTemplate kHouse = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::House,
			QStringLiteral("house"),
			QStringLiteral("House / EDM"),
			QStringLiteral("Four-on-the-floor kick, crisp 2 & 4 claps, offbeat open hats"),
			124,
			0.08f
		};
		t.primarySnareKey = GmDrumKey::Clap;
		t.kick[0] = {0.0f, 1.0f};
		t.kick[4] = {0.0f, 0.96f};
		t.kick[8] = {0.0f, 0.98f};
		t.kick[12] = {0.0f, 0.96f};
		t.kick[14] = {0.72f, 0.65f};
		t.kick[15] = {0.88f, 0.55f};

		t.snare[4] = {0.0f, 0.95f};
		t.snare[12] = {0.0f, 0.95f};
		t.snare[7] = {0.78f, 0.45f};
		t.snare[15] = {0.84f, 0.50f};

		// Offbeat open hats define classic house groove
		t.openHat[2] = {0.10f, 0.80f};
		t.openHat[6] = {0.10f, 0.80f};
		t.openHat[10] = {0.10f, 0.80f};
		t.openHat[14] = {0.10f, 0.85f};

		// Closed hats build 16th-note momentum with complexity
		t.closedHat[0] = {0.28f, 0.65f};
		t.closedHat[4] = {0.28f, 0.65f};
		t.closedHat[8] = {0.28f, 0.65f};
		t.closedHat[12] = {0.28f, 0.65f};
		t.closedHat[3] = {0.48f, 0.48f};
		t.closedHat[7] = {0.55f, 0.48f};
		t.closedHat[11] = {0.48f, 0.48f};
		t.closedHat[15] = {0.62f, 0.52f};
		t.closedHat[1] = {0.80f, 0.40f};
		t.closedHat[9] = {0.80f, 0.40f};

		t.perc[3] = {0.42f, 0.62f};
		t.perc[6] = {0.66f, 0.55f};
		t.perc[11] = {0.52f, 0.65f};
		t.perc[14] = {0.76f, 0.58f};
		t.crashOnDownbeat = true;
		return t;
	}();

	static const StyleTemplate kHipHop = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::HipHop,
			QStringLiteral("hiphop"),
			QStringLiteral("Hip-Hop / Boom Bap"),
			QStringLiteral("Head-nod syncopated kick, heavy backbeat snare, swung hats"),
			90,
			0.25f
		};
		t.primarySnareKey = GmDrumKey::Snare;
		t.kick[0] = {0.0f, 1.0f};
		t.kick[10] = {0.0f, 0.92f};
		t.kick[7] = {0.22f, 0.82f};
		t.kick[2] = {0.48f, 0.68f};
		t.kick[9] = {0.68f, 0.72f};
		t.kick[15] = {0.82f, 0.60f};

		t.snare[4] = {0.0f, 1.0f};
		t.snare[12] = {0.0f, 1.0f};
		t.snare[7] = {0.55f, 0.36f};
		t.snare[9] = {0.62f, 0.32f};
		t.snare[15] = {0.42f, 0.40f};

		for (int s = 0; s < 16; s += 2)
		{
			t.closedHat[s] = {0.05f, (s % 4 == 0) ? 0.82f : 0.62f};
		}
		t.closedHat[3] = {0.45f, 0.44f};
		t.closedHat[7] = {0.58f, 0.44f};
		t.closedHat[11] = {0.45f, 0.46f};
		t.closedHat[15] = {0.72f, 0.48f};
		t.openHat[14] = {0.32f, 0.72f};
		t.openHat[6] = {0.74f, 0.64f};

		t.perc[2] = {0.50f, 0.55f};
		t.perc[11] = {0.65f, 0.60f};
		return t;
	}();

	static const StyleTemplate kTrap = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Trap,
			QStringLiteral("trap"),
			QStringLiteral("Trap / Half-Time"),
			QStringLiteral("Syncopated 808-style kick, beat-3 snare, rapid hi-hat rolls"),
			140,
			0.05f
		};
		t.primarySnareKey = GmDrumKey::Clap;
		t.kick[0] = {0.0f, 1.0f};
		t.kick[10] = {0.0f, 0.90f};
		t.kick[6] = {0.28f, 0.86f};
		t.kick[13] = {0.50f, 0.82f};
		t.kick[3] = {0.70f, 0.75f};
		t.kick[14] = {0.84f, 0.72f};

		// Half-time snare/clap on beat 3 (step 8)
		t.snare[8] = {0.0f, 1.0f};
		t.snare[15] = {0.58f, 0.48f};
		t.snare[3] = {0.80f, 0.42f};

		for (int s = 0; s < 16; s += 2)
		{
			t.closedHat[s] = {0.0f, (s % 4 == 0) ? 0.82f : 0.66f};
		}
		for (int s = 1; s < 16; s += 2)
		{
			t.closedHat[s] = {0.32f, 0.54f};
		}
		t.openHat[4] = {0.42f, 0.74f};
		t.openHat[12] = {0.62f, 0.72f};

		t.perc[5] = {0.48f, 0.60f};
		t.perc[11] = {0.66f, 0.62f};
		t.trapHatRolls = true;
		return t;
	}();

	static const StyleTemplate kRock = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Rock,
			QStringLiteral("rock"),
			QStringLiteral("Pop / Rock"),
			QStringLiteral("Driving backbeat kit with 8th hats, accents, and tom fills"),
			118,
			0.0f
		};
		t.primarySnareKey = GmDrumKey::Snare;
		t.kick[0] = {0.0f, 1.0f};
		t.kick[8] = {0.0f, 0.95f};
		t.kick[10] = {0.22f, 0.86f};
		t.kick[6] = {0.48f, 0.78f};
		t.kick[2] = {0.72f, 0.70f};
		t.kick[14] = {0.82f, 0.76f};

		t.snare[4] = {0.0f, 1.0f};
		t.snare[12] = {0.0f, 1.0f};
		t.snare[7] = {0.66f, 0.38f};
		t.snare[15] = {0.76f, 0.45f};

		for (int s = 0; s < 16; s += 2)
		{
			t.closedHat[s] = {0.0f, (s % 4 == 0) ? 0.85f : 0.65f};
		}
		t.closedHat[3] = {0.60f, 0.45f};
		t.closedHat[11] = {0.60f, 0.45f};
		t.openHat[14] = {0.38f, 0.80f};

		t.perc[6] = {0.68f, 0.55f};
		t.perc[14] = {0.80f, 0.60f};
		t.crashOnDownbeat = true;
		return t;
	}();

	static const StyleTemplate kBreakbeat = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Breakbeat,
			QStringLiteral("breakbeat"),
			QStringLiteral("Breakbeat / DnB"),
			QStringLiteral("Syncopated breakbeat kick, ghost snares, shuffling 16th hats"),
			132,
			0.10f
		};
		t.primarySnareKey = GmDrumKey::Snare;
		t.kick[0] = {0.0f, 1.0f};
		t.kick[10] = {0.0f, 0.95f};
		t.kick[2] = {0.28f, 0.84f};
		t.kick[11] = {0.64f, 0.72f};
		t.kick[14] = {0.82f, 0.65f};

		// Classic breakbeat snare + ghost snares
		t.snare[4] = {0.0f, 1.0f};
		t.snare[12] = {0.0f, 0.98f};
		t.snare[7] = {0.20f, 0.42f};
		t.snare[9] = {0.36f, 0.38f};
		t.snare[15] = {0.48f, 0.45f};

		for (int s = 0; s < 16; s += 2)
		{
			t.closedHat[s] = {0.05f, (s % 4 == 0) ? 0.84f : 0.64f};
		}
		t.closedHat[1] = {0.52f, 0.44f};
		t.closedHat[5] = {0.40f, 0.46f};
		t.closedHat[13] = {0.40f, 0.46f};
		t.openHat[6] = {0.46f, 0.72f};
		t.openHat[14] = {0.30f, 0.78f};

		t.perc[3] = {0.54f, 0.58f};
		t.perc[11] = {0.68f, 0.62f};
		t.crashOnDownbeat = true;
		return t;
	}();

	switch (style)
	{
		case GrooveStyle::House:     return kHouse;
		case GrooveStyle::HipHop:    return kHipHop;
		case GrooveStyle::Trap:      return kTrap;
		case GrooveStyle::Rock:      return kRock;
		case GrooveStyle::Breakbeat: return kBreakbeat;
	}
	return kHouse;
}

} // namespace

std::vector<GrooveStyleInfo> GrooveGenerator::styles()
{
	return {
		getTemplate(GrooveStyle::House).info,
		getTemplate(GrooveStyle::HipHop).info,
		getTemplate(GrooveStyle::Trap).info,
		getTemplate(GrooveStyle::Rock).info,
		getTemplate(GrooveStyle::Breakbeat).info
	};
}

GrooveStyleInfo GrooveGenerator::styleInfo(GrooveStyle style)
{
	return getTemplate(style).info;
}

GrooveStyle GrooveGenerator::styleFromId(const QString& id, bool* found)
{
	const QString norm = id.trimmed().toLower();
	for (const auto& info : styles())
	{
		if (info.id == norm || info.displayName.toLower().contains(norm))
		{
			if (found) { *found = true; }
			return info.style;
		}
	}
	if (norm == "edm" || norm == "four_on_the_floor") { if (found) { *found = true; } return GrooveStyle::House; }
	if (norm == "boom_bap" || norm == "boombap" || norm == "hip_hop") { if (found) { *found = true; } return GrooveStyle::HipHop; }
	if (norm == "dnb" || norm == "drum_and_bass") { if (found) { *found = true; } return GrooveStyle::Breakbeat; }
	if (norm == "pop") { if (found) { *found = true; } return GrooveStyle::Rock; }

	if (found) { *found = false; }
	return GrooveStyle::House;
}

std::vector<GrooveNote> GrooveGenerator::generate(const GrooveParams& params)
{
	const StyleTemplate& tmpl = getTemplate(params.style);

	const float complexity = std::clamp(params.complexity, 0.0f, 1.0f);
	const float intensity = std::clamp(params.intensity, 0.0f, 1.0f);
	const float swing = std::clamp(params.swing, 0.0f, 0.6f);
	const float humanize = std::clamp(params.humanize, 0.0f, 1.0f);
	const float fillAmount = std::clamp(params.fillAmount, 0.0f, 1.0f);
	const int bars = std::clamp(params.bars, 1, 8);
	const int totalTicks = bars * kTicksPerBar;

	Rng rng(params.seed ^ (static_cast<uint32_t>(params.style) * 7919u));

	// Base velocity envelope driven by Y-axis (intensity: 0.0=soft ~48 .. 1.0=loud ~145)
	const float baseVol = 48.0f + intensity * 96.0f;

	std::vector<GrooveNote> notes;
	notes.reserve(static_cast<size_t>(bars) * 32);

	auto emitHit = [&](int key, int baseTick, int step16, int lengthTicks, float accent, int basePan, bool allowSwing) {
		int tick = baseTick;
		if (allowSwing && (step16 % 2 == 1))
		{
			// Classic 16th-note swing: delays odd 16ths smoothly up to +3..4 ticks
			tick += static_cast<int>(std::lround(swing * static_cast<float>(kTicksPer16th) * 0.5f));
		}
		if (humanize > 0.0f)
		{
			// Never push downbeat step 0 negative; keep micro-timing subtle (+/- 2 ticks max)
			const int jitter = static_cast<int>(std::lround(rng.nextSigned() * humanize * 2.0f));
			tick = std::clamp(tick + jitter, 0, totalTicks - 1);
		}
		else
		{
			tick = std::clamp(tick, 0, totalTicks - 1);
		}

		float vol = baseVol * accent;
		if (humanize > 0.0f)
		{
			vol *= (1.0f + rng.nextSigned() * humanize * 0.18f);
		}
		const int finalVol = std::clamp(static_cast<int>(std::lround(vol)), 15, 185);
		const int finalPan = std::clamp(basePan, -100, 100);
		notes.push_back(GrooveNote{key, tick, std::max(4, lengthTicks), finalVol, finalPan});
	};

	for (int bar = 0; bar < bars; ++bar)
	{
		const int barStart = bar * kTicksPerBar;
		const bool isLastBar = (bar == bars - 1);
		const bool doFill = isLastBar && fillAmount > 0.05f;

		// Optional crash cymbal accent on bar 0 downbeat when intensity is high
		if (bar == 0 && params.enableHats && tmpl.crashOnDownbeat && intensity >= 0.65f)
		{
			emitHit(GmDrumKey::Crash, barStart, 0, kTicksPer16th * 4, 0.88f, -15, false);
		}

		for (int step = 0; step < 16; ++step)
		{
			const int stepTick = barStart + step * kTicksPer16th;
			const bool inFillZone = doFill && (step >= 12);

			// Slight seeded threshold nudge for natural bar-to-bar variation on secondary hits
			const float seedNudge = (bar > 0 && params.seed > 1) ? (rng.nextSigned() * 0.06f) : 0.0f;

			// 1. Kick
			if (params.enableKick && !inFillZone)
			{
				const auto& sp = tmpl.kick[step];
				if (sp.threshold <= 1.0f && (complexity + (sp.threshold > 0.0f ? seedNudge : 0.0f)) >= sp.threshold)
				{
					emitHit(GmDrumKey::Kick, stepTick, step, kTicksPer16th, sp.accent, 0, true);
				}
			}

			// 2. Snare / Clap
			if (params.enableSnare && !inFillZone)
			{
				const auto& sp = tmpl.snare[step];
				if (sp.threshold <= 1.0f && (complexity + (sp.threshold > 0.0f ? seedNudge : 0.0f)) >= sp.threshold)
				{
					emitHit(tmpl.primarySnareKey, stepTick, step, kTicksPer16th, sp.accent, 0, true);
				}
			}

			// 3. Hi-Hats (open hats take priority over closed hats on the same step)
			if (params.enableHats && !inFillZone)
			{
				const auto& oh = tmpl.openHat[step];
				const bool fireOpen = (oh.threshold <= 1.0f)
					&& (complexity >= oh.threshold)
					&& (intensity >= 0.35f || params.style == GrooveStyle::House);

				if (fireOpen)
				{
					emitHit(GmDrumKey::OpenHat, stepTick, step, kTicksPer16th * 2, oh.accent, 18, true);
				}
				else
				{
					const auto& ch = tmpl.closedHat[step];
					if (ch.threshold <= 1.0f && (complexity + (ch.threshold > 0.0f ? seedNudge : 0.0f)) >= ch.threshold)
					{
						emitHit(GmDrumKey::ClosedHat, stepTick, step, kTicksPer16th, ch.accent, 16, true);

						// Signature Trap 32nd-note hi-hat rolls on steps 6, 11, 14, 15
						if (tmpl.trapHatRolls && complexity >= 0.45f
							&& (step == 6 || step == 11 || step == 14 || step == 15))
						{
							const float rollThreshold = (step == 14 || step == 15) ? 0.45f : 0.70f;
							if (complexity >= rollThreshold)
							{
								emitHit(GmDrumKey::ClosedHat, stepTick + kTicksPer32nd, step, kTicksPer32nd,
									ch.accent * 0.82f, 20, false);
							}
						}
					}
				}
			}

			// 4. Percussion / Rim accents
			if (params.enablePerc && !inFillZone)
			{
				const auto& pc = tmpl.perc[step];
				if (pc.threshold <= 1.0f && (complexity + seedNudge) >= pc.threshold)
				{
					const int pan = (step % 4 < 2) ? -25 : 25;
					emitHit(GmDrumKey::Rim, stepTick, step, kTicksPer16th, pc.accent, pan, true);
				}
			}

			// 5. Musical bar-end fill (steps 12..15 of final bar)
			if (inFillZone)
			{
				const int fillIdx = step - 12; // 0, 1, 2, 3
				const float fillStepThreshold = (fillIdx == 0) ? 0.10f
					: (fillIdx == 2) ? 0.30f
					: (fillIdx == 3) ? 0.50f
					: 0.72f;

				if (fillAmount >= fillStepThreshold)
				{
					if (params.enablePerc && (fillIdx == 1 || fillIdx == 2))
					{
						const int tomKey = (fillIdx == 1) ? GmDrumKey::HighTom : GmDrumKey::MidTom;
						const int tomPan = (fillIdx == 1) ? -22 : 12;
						emitHit(tomKey, stepTick, step, kTicksPer16th, 0.80f + 0.05f * fillIdx, tomPan, true);
					}
					else if (params.enableSnare)
					{
						emitHit(GmDrumKey::Snare, stepTick, step, kTicksPer16th, 0.82f + 0.06f * fillIdx, 0, true);
						if (fillIdx == 3 && fillAmount >= 0.75f)
						{
							// 32nd-note snare pickup right into the next bar
							emitHit(GmDrumKey::Snare, stepTick + kTicksPer32nd, step, kTicksPer32nd, 0.92f, 0, false);
						}
					}
				}
				else if (params.enableSnare && fillIdx == 0)
				{
					// Keep the beat-4 backbeat anchor if fill density is low
					emitHit(tmpl.primarySnareKey, stepTick, step, kTicksPer16th, 0.92f, 0, true);
				}
			}
		}
	}

	std::stable_sort(notes.begin(), notes.end(), [](const GrooveNote& a, const GrooveNote& b) {
		if (a.startTick != b.startTick) { return a.startTick < b.startTick; }
		return a.key < b.key;
	});

	return notes;
}

int GrooveGenerator::applyToTrack(InstrumentTrack* track, const GrooveParams& params, int startBar)
{
	if (!track) { return 0; }

	const int safeBar = std::max(0, startBar);
	const int bars = std::clamp(params.bars, 1, 8);
	const TimePos clipPos(safeBar * kTicksPerBar);
	const TimePos clipLen(bars * kTicksPerBar);

	MidiClip* clip = nullptr;
	for (Clip* c : track->getClips())
	{
		if (c->startPosition() == clipPos)
		{
			clip = dynamic_cast<MidiClip*>(c);
			break;
		}
	}
	if (!clip)
	{
		clip = dynamic_cast<MidiClip*>(track->createClip(clipPos));
	}
	if (!clip) { return 0; }

	clip->clearNotes();
	clip->changeLength(clipLen);

	const auto generated = generate(params);
	for (const GrooveNote& gn : generated)
	{
		Note n(
			TimePos(gn.lengthTicks),
			TimePos(gn.startTick),
			gn.key,
			static_cast<volume_t>(std::clamp(gn.volume, 0, static_cast<int>(MaxVolume))),
			static_cast<panning_t>(std::clamp(gn.panning, static_cast<int>(PanningLeft), static_cast<int>(PanningRight))));
		clip->addNote(n, false);
	}

	clip->rearrangeAllNotes();
	if (auto* song = Engine::getSong())
	{
		song->updateLength();
		song->setModified();
	}

	return static_cast<int>(generated.size());
}

DrumKitPreset GrooveGenerator::kitPresetForStyle(GrooveStyle style)
{
	switch (style)
	{
		case GrooveStyle::House:
			return DrumKitPreset{
				GrooveStyle::House,
				QStringLiteral("Electronic Club Kit"),
				QStringLiteral("Electronic"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Electronic)"), QStringLiteral("drums/kick_hard01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Clap / Snare"),      QStringLiteral("drums/clap01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed01.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened01.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Perc (Clav)"),       QStringLiteral("drums/clav01.ogg") }
				}}
			};
		case GrooveStyle::Trap:
			return DrumKitPreset{
				GrooveStyle::Trap,
				QStringLiteral("Electronic Trap Kit"),
				QStringLiteral("Electronic"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Sub/808)"),    QStringLiteral("drums/kick_long01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Electro)"),   QStringLiteral("drums/snare_electro01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed01.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened01.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Perc (Rim)"),        QStringLiteral("drums/rim01.ogg") }
				}}
			};
		case GrooveStyle::HipHop:
			return DrumKitPreset{
				GrooveStyle::HipHop,
				QStringLiteral("Hip-Hop Boom Bap Kit"),
				QStringLiteral("Hip-Hop"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Hip-Hop)"),    QStringLiteral("drums/kick_hiphop01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Hip-Hop)"),   QStringLiteral("drums/snare_hiphop01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed03.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened02.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Perc (Rim)"),        QStringLiteral("drums/rim01.ogg") }
				}}
			};
		case GrooveStyle::Rock:
			return DrumKitPreset{
				GrooveStyle::Rock,
				QStringLiteral("Natural Acoustic Kit"),
				QStringLiteral("Acoustic"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Acoustic)"),   QStringLiteral("drums/bassdrum_acoustic01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Acoustic)"),  QStringLiteral("drums/snare_acoustic01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed04.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened01.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Tom / Perc"),        QStringLiteral("drums/tom01.ogg") }
				}}
			};
		case GrooveStyle::Breakbeat:
			return DrumKitPreset{
				GrooveStyle::Breakbeat,
				QStringLiteral("Breakbeat Kit"),
				QStringLiteral("Breakbeat"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Break)"),      QStringLiteral("drums/kick01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Break)"),     QStringLiteral("drums/snare_short01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed03.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened02.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Perc (Shaker)"),     QStringLiteral("drums/shaker01.ogg") }
				}}
			};
	}
	return kitPresetForStyle(GrooveStyle::House);
}

DrumRole GrooveGenerator::roleForGmDrumKey(int gmKey)
{
	switch (gmKey)
	{
		case GmDrumKey::Kick:
			return DrumRole::Kick;
		case GmDrumKey::Snare:
		case GmDrumKey::Clap:
			return DrumRole::Snare;
		case GmDrumKey::ClosedHat:
			return DrumRole::ClosedHat;
		case GmDrumKey::OpenHat:
		case GmDrumKey::Crash:
			return DrumRole::OpenHat;
		default:
			return DrumRole::Perc;
	}
}

PatternDrumMapping GrooveGenerator::autoDetectPatternTracks(PatternStore* patternStore)
{
	PatternDrumMapping mapping;
	if (!patternStore) { return mapping; }

	std::set<InstrumentTrack*> assigned;

	auto matchesAny = [](const QString& lower, std::initializer_list<const char*> tokens) {
		for (const char* tok : tokens)
		{
			if (lower.contains(QString::fromLatin1(tok))) { return true; }
		}
		return false;
	};

	// Two passes: exact/specific roles first (OpenHat before ClosedHat, Snare before generic Clap/Perc)
	for (Track* t : patternStore->tracks())
	{
		if (!t || t->type() != Track::Type::Instrument) { continue; }
		auto* it = static_cast<InstrumentTrack*>(t);
		const QString lower = it->name().toLower();

		if (!mapping.kick && matchesAny(lower, {"kick", "kicker", "bassdrum", "bass drum", "bd", "808"}))
		{
			mapping.kick = it;
			assigned.insert(it);
		}
		else if (!mapping.openHat && matchesAny(lower, {"open"}) && matchesAny(lower, {"hat", "hh", "hihat", "hi-hat"}))
		{
			mapping.openHat = it;
			assigned.insert(it);
		}
		else if (!mapping.openHat && matchesAny(lower, {"oh_", "ohat", "openhat", "hihat_opened"}))
		{
			mapping.openHat = it;
			assigned.insert(it);
		}
		else if (!mapping.closedHat && matchesAny(lower, {"hat", "hihat", "hi-hat", "chh", "hh"}))
		{
			mapping.closedHat = it;
			assigned.insert(it);
		}
		else if (!mapping.snare && matchesAny(lower, {"snare", "sd", "clap"}))
		{
			mapping.snare = it;
			assigned.insert(it);
		}
		else if (!mapping.perc && matchesAny(lower, {"perc", "rim", "tom", "shaker", "clav", "cowbell", "conga", "bongo", "crash", "ride", "clap"}))
		{
			mapping.perc = it;
			assigned.insert(it);
		}
	}

	// Second pass: if snare is mapped and there is an unassigned clap track, map it to perc
	if (!mapping.perc)
	{
		for (Track* t : patternStore->tracks())
		{
			if (!t || t->type() != Track::Type::Instrument) { continue; }
			auto* it = static_cast<InstrumentTrack*>(t);
			if (assigned.count(it)) { continue; }
			const QString lower = it->name().toLower();
			if (matchesAny(lower, {"clap", "perc", "rim", "tom", "shaker", "clav"}))
			{
				mapping.perc = it;
				assigned.insert(it);
				break;
			}
		}
	}

	return mapping;
}

PatternDrumMapping GrooveGenerator::loadStyleDrumKit(
	PatternStore* patternStore,
	GrooveStyle style,
	bool onlyMissing)
{
	PatternDrumMapping mapping = onlyMissing
		? autoDetectPatternTracks(patternStore)
		: PatternDrumMapping{};

	if (!patternStore) { return mapping; }

	const DrumKitPreset preset = kitPresetForStyle(style);
	const QString samplesDir = ConfigManager::inst()->factorySamplesDir();

	for (const DrumKitSampleSpec& spec : preset.pieces)
	{
		if (onlyMissing && mapping.trackForRole(spec.role) != nullptr)
		{
			continue;
		}

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, patternStore));
		if (!track) { continue; }

		track->loadInstrument(QStringLiteral("audiofileprocessor"));
		const QString fullSamplePath = QDir(samplesDir).filePath(spec.relativeSamplePath);
		if (track->instrument() && QFileInfo::exists(fullSamplePath))
		{
			track->instrument()->loadFile(fullSamplePath);
		}
		track->setName(spec.trackName);
		mapping.setTrackForRole(spec.role, track);
	}

	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}

	return mapping;
}

int GrooveGenerator::applyToPattern(
	PatternStore* patternStore,
	int patternIndex,
	const GrooveParams& params,
	const PatternDrumMapping& mapping)
{
	if (!patternStore || patternIndex < 0 || !mapping.hasAnyTrack())
	{
		return 0;
	}

	if (patternStore->numOfPatterns() <= patternIndex)
	{
		if (auto* song = Engine::getSong())
		{
			while (patternStore->numOfPatterns() <= patternIndex)
			{
				song->addPatternTrack();
			}
		}
	}

	const int bars = std::clamp(params.bars, 1, 8);
	const int stepsPerBar = std::max(1, TimePos::stepsPerBar());
	const int targetSteps = bars * stepsPerBar;

	// Collect unique mapped tracks & prepare their BeatClips for this pattern
	std::vector<InstrumentTrack*> uniqueTracks;
	auto registerTrack = [&uniqueTracks](InstrumentTrack* tr) {
		if (tr && std::ranges::find(uniqueTracks, tr) == uniqueTracks.end())
		{
			uniqueTracks.push_back(tr);
		}
	};
	registerTrack(mapping.kick);
	registerTrack(mapping.snare);
	registerTrack(mapping.closedHat);
	registerTrack(mapping.openHat);
	registerTrack(mapping.perc);

	auto clipForTrack = [patternIndex](InstrumentTrack* track) -> MidiClip* {
		if (!track) { return nullptr; }
		if (patternIndex >= track->numOfClips())
		{
			track->createClipsForPattern(patternIndex);
		}
		return dynamic_cast<MidiClip*>(track->getClip(patternIndex));
	};

	for (InstrumentTrack* track : uniqueTracks)
	{
		if (MidiClip* clip = clipForTrack(track))
		{
			clip->addJournalCheckPoint();
			clip->clearNotes();
			clip->setStepCount(targetSteps);
		}
	}

	const auto generated = generate(params);
	int writtenHits = 0;

	for (const GrooveNote& gn : generated)
	{
		const DrumRole role = roleForGmDrumKey(gn.key);
		InstrumentTrack* targetTrack = mapping.trackForRole(role);
		if (!targetTrack && role == DrumRole::OpenHat)
		{
			// Graceful fallback: route open hats to closed hat track if no open hat track is mapped
			targetTrack = mapping.closedHat;
		}
		if (!targetTrack) { continue; }

		MidiClip* clip = clipForTrack(targetTrack);
		if (!clip) { continue; }

		const int step = std::clamp(
			static_cast<int>(std::lround(static_cast<double>(gn.startTick) / static_cast<double>(kTicksPer16th))),
			0, targetSteps - 1);
		const auto vol = static_cast<volume_t>(std::clamp(gn.volume, 0, static_cast<int>(MaxVolume)));
		const auto pan = static_cast<panning_t>(std::clamp(gn.panning, static_cast<int>(PanningLeft), static_cast<int>(PanningRight)));

		if (Note* existing = clip->noteAtStep(step))
		{
			if (vol > existing->getVolume())
			{
				existing->setVolume(vol);
				existing->setPanning(pan);
			}
		}
		else if (Note* stepNote = clip->addStepNote(step))
		{
			stepNote->setVolume(vol);
			stepNote->setPanning(pan);
			++writtenHits;
		}
	}

	MidiClip* lastClip = nullptr;
	for (InstrumentTrack* track : uniqueTracks)
	{
		if (MidiClip* clip = clipForTrack(track))
		{
			clip->rearrangeAllNotes();
			clip->updateLength();
			emit clip->dataChanged();
			lastClip = clip;
		}
	}

	if (lastClip)
	{
		patternStore->updatePatternTrack(lastClip);
	}
	if (auto* song = Engine::getSong())
	{
		song->updateLength();
		song->setModified();
	}

	return writtenHits;
}

} // namespace lmms
