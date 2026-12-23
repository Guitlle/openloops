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
#include <QMetaObject>

#include "ConfigManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "Note.h"
#include "PatternStore.h"
#include "Plugin.h"
#include "Song.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

constexpr int kTicksPerBar = DefaultTicksPerBar;     // 192
constexpr int kTicksPer16th = kTicksPerBar / 16;     // 12
constexpr int kTicksPer32nd = kTicksPerBar / 32;     // 6
constexpr int kTicksPerTriplet8 = kTicksPerBar / 12; // 16

struct StepSpec
{
	float threshold = 2.0f; //!< Fires when complexity >= threshold (>1.0 = never)
	float accent = 0.7f;    //!< Relative velocity multiplier (0.2..1.0)
};

struct GrooveVariation
{
	int stepsPerBar = 16; //!< 16 for standard 4/4, 12 for 12/8 triplet shuffle (Blues)
	int primarySnareKey = GmDrumKey::Snare;
	int primaryHatKey = GmDrumKey::ClosedHat;
	int percKey = GmDrumKey::Rim;
	std::array<StepSpec, 16> kick{};
	std::array<StepSpec, 16> snare{};
	std::array<StepSpec, 16> closedHat{};
	std::array<StepSpec, 16> openHat{};
	std::array<StepSpec, 16> perc{};
	bool trapHatRolls = false;
	bool crashOnDownbeat = false;
	bool layerClapInChorus = false;
	bool useRideInChorus = false;
};

struct StyleTemplate
{
	GrooveStyleInfo info;
	std::array<GrooveVariation, 3> variations{};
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
			QStringLiteral("Four-on-the-floor club grooves, crisp claps, offbeat open hats & rolling 16ths"),
			124,
			0.08f
		};

		// Var 0: Classic 4x4 Club
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Clap;
			v.crashOnDownbeat = true;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[4] = {0.0f, 0.96f};
			v.kick[8] = {0.0f, 0.98f}; v.kick[12] = {0.0f, 0.96f};
			v.kick[14] = {0.72f, 0.65f}; v.kick[15] = {0.88f, 0.55f};
			v.snare[4] = {0.0f, 0.95f}; v.snare[12] = {0.0f, 0.95f};
			v.snare[7] = {0.78f, 0.45f}; v.snare[15] = {0.84f, 0.50f};
			v.openHat[2] = {0.08f, 0.82f}; v.openHat[6] = {0.08f, 0.82f};
			v.openHat[10] = {0.08f, 0.82f}; v.openHat[14] = {0.08f, 0.86f};
			v.closedHat[0] = {0.28f, 0.62f}; v.closedHat[4] = {0.28f, 0.62f};
			v.closedHat[8] = {0.28f, 0.62f}; v.closedHat[12] = {0.28f, 0.62f};
			v.closedHat[3] = {0.48f, 0.48f}; v.closedHat[7] = {0.55f, 0.48f};
			v.closedHat[11] = {0.48f, 0.48f}; v.closedHat[15] = {0.62f, 0.52f};
			v.perc[3] = {0.42f, 0.62f}; v.perc[11] = {0.52f, 0.65f};
		}

		// Var 1: Deep / Minimal Offbeat
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Clap;
			v.percKey = GmDrumKey::Shaker;
			v.crashOnDownbeat = true;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[4] = {0.0f, 0.94f};
			v.kick[8] = {0.0f, 0.96f}; v.kick[12] = {0.0f, 0.94f};
			v.kick[11] = {0.62f, 0.62f};
			v.snare[4] = {0.0f, 0.88f}; v.snare[12] = {0.0f, 0.90f};
			v.snare[14] = {0.58f, 0.44f};
			v.openHat[6] = {0.10f, 0.80f}; v.openHat[14] = {0.10f, 0.84f};
			v.openHat[2] = {0.55f, 0.72f}; v.openHat[10] = {0.55f, 0.72f};
			for (int s = 1; s < 16; s += 2) { v.closedHat[s] = {0.22f, 0.52f}; }
			v.perc[2] = {0.18f, 0.58f}; v.perc[6] = {0.18f, 0.58f};
			v.perc[10] = {0.18f, 0.58f}; v.perc[14] = {0.18f, 0.62f};
			v.perc[3] = {0.56f, 0.45f}; v.perc[11] = {0.56f, 0.45f};
		}

		// Var 2: Tech-House Rolling 16ths
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Clap;
			v.crashOnDownbeat = true;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[4] = {0.0f, 0.97f};
			v.kick[8] = {0.0f, 0.98f}; v.kick[12] = {0.0f, 0.97f};
			v.kick[14] = {0.38f, 0.72f};
			v.snare[4] = {0.0f, 0.96f}; v.snare[12] = {0.0f, 0.96f};
			v.snare[3] = {0.60f, 0.40f}; v.snare[11] = {0.65f, 0.42f};
			v.openHat[2] = {0.05f, 0.84f}; v.openHat[10] = {0.05f, 0.84f};
			v.openHat[6] = {0.35f, 0.78f}; v.openHat[14] = {0.35f, 0.82f};
			for (int s = 0; s < 16; ++s)
			{
				v.closedHat[s] = {(s % 2 == 0) ? 0.15f : 0.35f, (s % 4 == 2) ? 0.72f : 0.48f};
			}
			v.perc[1] = {0.48f, 0.55f}; v.perc[7] = {0.36f, 0.64f};
			v.perc[9] = {0.52f, 0.55f}; v.perc[15] = {0.44f, 0.62f};
		}
		return t;
	}();

	static const StyleTemplate kHipHop = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::HipHop,
			QStringLiteral("hiphop"),
			QStringLiteral("Hip-Hop / Boom Bap"),
			QStringLiteral("Head-nod syncopated kicks, heavy backbeat snares, swung hats & ghost hits"),
			90,
			0.26f
		};

		// Var 0: Classic Boom Bap
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Snare;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[10] = {0.0f, 0.92f};
			v.kick[7] = {0.22f, 0.82f}; v.kick[2] = {0.48f, 0.68f};
			v.kick[9] = {0.68f, 0.72f}; v.kick[15] = {0.82f, 0.60f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[7] = {0.55f, 0.36f}; v.snare[9] = {0.62f, 0.32f}; v.snare[15] = {0.42f, 0.40f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.05f, (s % 4 == 0) ? 0.82f : 0.60f}; }
			v.closedHat[3] = {0.45f, 0.44f}; v.closedHat[11] = {0.45f, 0.46f};
			v.openHat[14] = {0.32f, 0.72f};
			v.perc[2] = {0.50f, 0.55f}; v.perc[11] = {0.65f, 0.60f};
		}

		// Var 1: Dilla / Laid-Back Bounce
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Snare;
			v.percKey = GmDrumKey::Shaker;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[3] = {0.18f, 0.80f};
			v.kick[10] = {0.0f, 0.94f}; v.kick[11] = {0.46f, 0.76f};
			v.kick[6] = {0.72f, 0.68f};
			v.snare[4] = {0.0f, 0.98f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[1] = {0.66f, 0.32f}; v.snare[9] = {0.38f, 0.36f}; v.snare[15] = {0.54f, 0.42f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.08f, (s % 4 == 2) ? 0.76f : 0.56f}; }
			v.closedHat[5] = {0.42f, 0.42f}; v.closedHat[13] = {0.42f, 0.44f};
			v.openHat[6] = {0.38f, 0.70f}; v.openHat[14] = {0.52f, 0.72f};
			v.perc[2] = {0.30f, 0.50f}; v.perc[10] = {0.30f, 0.52f};
		}

		// Var 2: East Coast Sparse Grit
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Snare;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[2] = {0.15f, 0.86f};
			v.kick[8] = {0.0f, 0.94f}; v.kick[10] = {0.30f, 0.82f};
			v.kick[14] = {0.68f, 0.74f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[7] = {0.40f, 0.38f}; v.snare[15] = {0.50f, 0.44f};
			for (int s = 0; s < 16; s += 4) { v.closedHat[s] = {0.0f, 0.80f}; }
			for (int s = 2; s < 16; s += 4) { v.closedHat[s] = {0.20f, 0.58f}; }
			v.closedHat[7] = {0.52f, 0.46f}; v.closedHat[15] = {0.52f, 0.48f};
			v.openHat[14] = {0.28f, 0.76f};
			v.perc[6] = {0.42f, 0.60f}; v.perc[14] = {0.60f, 0.62f};
		}
		return t;
	}();

	static const StyleTemplate kTrap = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Trap,
			QStringLiteral("trap"),
			QStringLiteral("Trap / Half-Time"),
			QStringLiteral("Syncopated 808 kicks, beat-3 snare/claps & rapid 32nd hi-hat rolls"),
			140,
			0.05f
		};

		// Var 0: Classic Half-Time 808
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Clap;
			v.trapHatRolls = true;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[10] = {0.0f, 0.90f};
			v.kick[6] = {0.28f, 0.86f}; v.kick[13] = {0.50f, 0.82f};
			v.kick[3] = {0.70f, 0.75f}; v.kick[14] = {0.84f, 0.72f};
			v.snare[8] = {0.0f, 1.0f}; v.snare[15] = {0.58f, 0.48f}; v.snare[3] = {0.80f, 0.42f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.0f, (s % 4 == 0) ? 0.82f : 0.66f}; }
			for (int s = 1; s < 16; s += 2) { v.closedHat[s] = {0.32f, 0.54f}; }
			v.openHat[4] = {0.42f, 0.74f}; v.openHat[12] = {0.62f, 0.72f};
			v.perc[5] = {0.48f, 0.60f}; v.perc[11] = {0.66f, 0.62f};
		}

		// Var 1: Bouncy Double-Kick
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Snare;
			v.trapHatRolls = true;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[2] = {0.15f, 0.86f};
			v.kick[7] = {0.32f, 0.84f}; v.kick[10] = {0.0f, 0.92f};
			v.kick[14] = {0.48f, 0.80f};
			v.snare[8] = {0.0f, 1.0f}; v.snare[14] = {0.62f, 0.44f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.0f, 0.78f}; }
			v.closedHat[3] = {0.25f, 0.56f}; v.closedHat[7] = {0.25f, 0.56f};
			v.closedHat[11] = {0.25f, 0.56f}; v.closedHat[15] = {0.25f, 0.60f};
			v.openHat[2] = {0.38f, 0.74f}; v.openHat[10] = {0.56f, 0.74f};
			v.perc[4] = {0.40f, 0.64f}; v.perc[12] = {0.54f, 0.64f};
		}

		// Var 2: Dark Minimal Stutter
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Clap;
			v.trapHatRolls = true;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[9] = {0.20f, 0.88f};
			v.kick[10] = {0.0f, 0.92f}; v.kick[15] = {0.55f, 0.78f};
			v.snare[8] = {0.0f, 1.0f}; v.snare[11] = {0.48f, 0.52f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.0f, (s == 0 || s == 8) ? 0.84f : 0.60f}; }
			v.closedHat[5] = {0.40f, 0.52f}; v.closedHat[13] = {0.40f, 0.54f};
			v.openHat[6] = {0.36f, 0.76f}; v.openHat[14] = {0.46f, 0.78f};
			v.perc[3] = {0.44f, 0.58f}; v.perc[13] = {0.60f, 0.62f};
		}
		return t;
	}();

	static const StyleTemplate kRock = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Rock,
			QStringLiteral("rock"),
			QStringLiteral("Pop / Rock"),
			QStringLiteral("Driving backbeat kits with 8th/16th hats, ride choruses & tom fills"),
			118,
			0.0f
		};

		// Var 0: Straight 8ths Anthem
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Snare;
			v.crashOnDownbeat = true;
			v.useRideInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[8] = {0.0f, 0.95f};
			v.kick[10] = {0.22f, 0.86f}; v.kick[6] = {0.48f, 0.78f};
			v.kick[14] = {0.72f, 0.76f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[7] = {0.66f, 0.38f}; v.snare[15] = {0.76f, 0.45f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.0f, (s % 4 == 0) ? 0.85f : 0.65f}; }
			v.openHat[14] = {0.38f, 0.80f};
			v.perc[6] = {0.68f, 0.55f};
		}

		// Var 1: Driving 16ths Pop-Rock
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Snare;
			v.crashOnDownbeat = true;
			v.useRideInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[3] = {0.24f, 0.82f};
			v.kick[6] = {0.0f, 0.90f}; v.kick[8] = {0.34f, 0.88f};
			v.kick[10] = {0.0f, 0.92f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[7] = {0.50f, 0.40f}; v.snare[15] = {0.62f, 0.46f};
			for (int s = 0; s < 16; ++s)
			{
				v.closedHat[s] = {(s % 2 == 0) ? 0.0f : 0.25f, (s % 4 == 0) ? 0.84f : 0.54f};
			}
			v.openHat[6] = {0.48f, 0.78f}; v.openHat[14] = {0.36f, 0.82f};
		}

		// Var 2: Syncopated Alt / Punk Drive
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Snare;
			v.crashOnDownbeat = true;
			v.useRideInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[2] = {0.16f, 0.86f};
			v.kick[6] = {0.36f, 0.84f}; v.kick[8] = {0.0f, 0.96f};
			v.kick[10] = {0.16f, 0.88f}; v.kick[14] = {0.52f, 0.82f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[15] = {0.48f, 0.54f};
			for (int s = 0; s < 16; s += 2) { v.openHat[s] = {0.45f, 0.74f}; v.closedHat[s] = {0.0f, 0.82f}; }
		}
		return t;
	}();

	static const StyleTemplate kBreakbeat = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Breakbeat,
			QStringLiteral("breakbeat"),
			QStringLiteral("Breakbeat"),
			QStringLiteral("Syncopated breaks, UK 2-step & classic Amen rhythms"),
			132,
			0.10f
		};

		// Var 0: Classic Funky / Amen Break
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Snare;
			v.crashOnDownbeat = true;
			v.useRideInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[2] = {0.18f, 0.88f};
			v.kick[10] = {0.0f, 0.95f}; v.kick[11] = {0.44f, 0.78f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 0.98f};
			v.snare[7] = {0.18f, 0.44f}; v.snare[9] = {0.32f, 0.40f}; v.snare[15] = {0.42f, 0.48f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.05f, (s % 4 == 0) ? 0.84f : 0.64f}; }
			v.closedHat[5] = {0.40f, 0.46f}; v.closedHat[13] = {0.40f, 0.46f};
			v.openHat[6] = {0.46f, 0.72f}; v.openHat[14] = {0.30f, 0.78f};
			v.perc[3] = {0.54f, 0.58f};
		}

		// Var 1: UK 2-Step Garage
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Snare;
			v.percKey = GmDrumKey::Rim;
			v.kick[0] = {0.0f, 1.0f}; v.kick[6] = {0.16f, 0.86f};
			v.kick[10] = {0.0f, 0.92f}; v.kick[14] = {0.52f, 0.76f};
			v.snare[4] = {0.0f, 0.96f}; v.snare[12] = {0.0f, 0.96f};
			v.snare[7] = {0.45f, 0.42f}; v.snare[15] = {0.34f, 0.48f};
			v.closedHat[2] = {0.0f, 0.82f}; v.closedHat[3] = {0.26f, 0.54f};
			v.closedHat[6] = {0.0f, 0.76f}; v.closedHat[9] = {0.30f, 0.56f};
			v.closedHat[10] = {0.0f, 0.82f}; v.closedHat[14] = {0.0f, 0.78f};
			v.openHat[2] = {0.42f, 0.74f}; v.openHat[14] = {0.38f, 0.78f};
			v.perc[3] = {0.28f, 0.62f}; v.perc[11] = {0.36f, 0.64f};
		}

		// Var 2: DnB Rolling Two-Step
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Snare;
			v.crashOnDownbeat = true;
			v.useRideInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[10] = {0.0f, 0.98f};
			v.kick[14] = {0.65f, 0.74f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[7] = {0.15f, 0.46f}; v.snare[9] = {0.22f, 0.42f}; v.snare[15] = {0.35f, 0.50f};
			for (int s = 0; s < 16; ++s)
			{
				v.closedHat[s] = {(s % 2 == 0) ? 0.0f : 0.28f, (s % 4 == 2) ? 0.82f : 0.56f};
			}
			v.openHat[14] = {0.40f, 0.78f};
		}
		return t;
	}();

	static const StyleTemplate kBlues = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Blues,
			QStringLiteral("blues"),
			QStringLiteral("Blues / 12/8 Shuffle"),
			QStringLiteral("Authentic 12/8 triplet shuffle, slow blues ride & Chicago boogie turnarounds"),
			86,
			0.0f // Native 12-step triplet grid provides authentic swing automatically
		};

		// Var 0: Chicago Blues Shuffle (12 triplet 8th steps: 0..11)
		{
			auto& v = t.variations[0];
			v.stepsPerBar = 12;
			v.primarySnareKey = GmDrumKey::Snare;
			v.primaryHatKey = GmDrumKey::Ride;
			v.useRideInChorus = true;
			v.crashOnDownbeat = true;
			// Shuffle ride/hat: beats 1, a, 2, a, 3, a, 4, a -> steps 0, 2, 3, 5, 6, 8, 9, 11
			for (int b = 0; b < 4; ++b)
			{
				v.closedHat[b * 3] = {0.0f, (b % 2 == 0) ? 0.84f : 0.74f};
				v.closedHat[b * 3 + 2] = {0.0f, 0.62f};
			}
			v.openHat[11] = {0.42f, 0.76f};
			v.kick[0] = {0.0f, 1.0f}; v.kick[6] = {0.0f, 0.94f};
			v.kick[5] = {0.35f, 0.72f}; v.kick[11] = {0.45f, 0.74f};
			v.snare[3] = {0.0f, 0.96f}; v.snare[9] = {0.0f, 0.98f};
			v.snare[5] = {0.52f, 0.38f}; v.snare[11] = {0.68f, 0.42f};
			v.perc[3] = {0.60f, 0.50f}; v.perc[9] = {0.60f, 0.50f};
		}

		// Var 1: Slow 12/8 Blues
		{
			auto& v = t.variations[1];
			v.stepsPerBar = 12;
			v.primarySnareKey = GmDrumKey::Snare;
			v.primaryHatKey = GmDrumKey::Ride;
			v.useRideInChorus = true;
			// Rolling 12/8 triplet pulse on all 12 steps
			for (int s = 0; s < 12; ++s)
			{
				const int sub = s % 3;
				v.closedHat[s] = {(sub == 1) ? 0.20f : 0.0f, (sub == 0) ? 0.84f : (sub == 2 ? 0.66f : 0.46f)};
			}
			v.kick[0] = {0.0f, 1.0f}; v.kick[5] = {0.28f, 0.76f};
			v.kick[6] = {0.0f, 0.90f}; v.kick[11] = {0.50f, 0.72f};
			v.snare[3] = {0.0f, 0.94f}; v.snare[9] = {0.0f, 0.98f};
			v.snare[2] = {0.56f, 0.34f}; v.snare[8] = {0.46f, 0.36f};
			v.openHat[11] = {0.48f, 0.74f};
		}

		// Var 2: Blues Rock Boogie
		{
			auto& v = t.variations[2];
			v.stepsPerBar = 12;
			v.primarySnareKey = GmDrumKey::Snare;
			v.primaryHatKey = GmDrumKey::ClosedHat;
			v.crashOnDownbeat = true;
			v.useRideInChorus = true;
			for (int b = 0; b < 4; ++b)
			{
				v.closedHat[b * 3] = {0.0f, 0.86f};
				v.closedHat[b * 3 + 2] = {0.0f, 0.68f};
			}
			v.openHat[5] = {0.36f, 0.76f}; v.openHat[11] = {0.32f, 0.80f};
			v.kick[0] = {0.0f, 1.0f}; v.kick[2] = {0.16f, 0.82f};
			v.kick[6] = {0.0f, 0.96f}; v.kick[8] = {0.24f, 0.84f};
			v.kick[11] = {0.58f, 0.76f};
			v.snare[3] = {0.0f, 1.0f}; v.snare[9] = {0.0f, 1.0f};
			v.snare[5] = {0.62f, 0.44f};
		}
		return t;
	}();

	static const StyleTemplate kFunk = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::Funk,
			QStringLiteral("funk"),
			QStringLiteral("Funk / Pocket"),
			QStringLiteral("Tight 'On The One' syncopation, ghost snares, barked open hats & disco pocket"),
			106,
			0.14f
		};

		// Var 0: "The One" 16th Pocket
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Snare;
			v.useRideInChorus = true;
			v.crashOnDownbeat = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[6] = {0.18f, 0.84f};
			v.kick[10] = {0.0f, 0.92f}; v.kick[11] = {0.52f, 0.76f};
			v.kick[14] = {0.72f, 0.70f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 1.0f};
			v.snare[7] = {0.24f, 0.42f}; v.snare[9] = {0.32f, 0.40f}; v.snare[15] = {0.38f, 0.46f};
			for (int s = 0; s < 16; ++s)
			{
				v.closedHat[s] = {(s % 2 == 0) ? 0.0f : 0.22f, (s % 4 == 0) ? 0.82f : 0.52f};
			}
			v.openHat[14] = {0.26f, 0.80f}; v.openHat[6] = {0.58f, 0.74f};
			v.perc[3] = {0.48f, 0.56f}; v.perc[11] = {0.60f, 0.58f};
		}

		// Var 1: Ghost-Note Syncopation
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Snare;
			v.percKey = GmDrumKey::Shaker;
			v.useRideInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[3] = {0.20f, 0.84f};
			v.kick[10] = {0.0f, 0.90f}; v.kick[13] = {0.44f, 0.78f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 0.98f};
			v.snare[1] = {0.42f, 0.34f}; v.snare[7] = {0.18f, 0.40f};
			v.snare[9] = {0.28f, 0.38f}; v.snare[15] = {0.34f, 0.44f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.0f, 0.76f}; }
			v.closedHat[3] = {0.34f, 0.50f}; v.closedHat[11] = {0.34f, 0.50f};
			v.openHat[2] = {0.44f, 0.74f}; v.openHat[14] = {0.30f, 0.78f};
			for (int s = 0; s < 16; s += 2) { v.perc[s] = {0.40f, 0.48f}; }
		}

		// Var 2: Disco / Nu-Funk Four-on-the-Floor
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Snare;
			v.layerClapInChorus = true;
			v.crashOnDownbeat = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[4] = {0.0f, 0.95f};
			v.kick[8] = {0.0f, 0.98f}; v.kick[12] = {0.0f, 0.95f};
			v.kick[14] = {0.46f, 0.74f};
			v.snare[4] = {0.0f, 0.96f}; v.snare[12] = {0.0f, 0.96f};
			v.snare[15] = {0.58f, 0.44f};
			v.openHat[2] = {0.08f, 0.84f}; v.openHat[6] = {0.08f, 0.84f};
			v.openHat[10] = {0.08f, 0.84f}; v.openHat[14] = {0.08f, 0.88f};
			for (int s = 0; s < 16; ++s) { v.closedHat[s] = {0.26f, 0.52f}; }
		}
		return t;
	}();

	static const StyleTemplate kDrumNBass = []() {
		StyleTemplate t;
		t.info = {
			GrooveStyle::DrumNBass,
			QStringLiteral("dnb"),
			QStringLiteral("Drum & Bass"),
			QStringLiteral("174 BPM two-step rollers, ghost snares, rapid hi-hats & neuro breaks"),
			174,
			0.04f
		};

		// Var 0: Classic Two-Step Roller
		{
			auto& v = t.variations[0];
			v.primarySnareKey = GmDrumKey::Snare;
			v.percKey = GmDrumKey::Shaker;
			v.layerClapInChorus = false;
			v.kick[0] = {0.0f, 1.0f}; v.kick[10] = {0.0f, 0.96f};
			v.kick[2] = {0.72f, 0.80f}; v.kick[11] = {0.82f, 0.76f};
			v.snare[4] = {0.0f, 0.98f}; v.snare[12] = {0.0f, 0.98f};
			v.snare[7] = {0.36f, 0.56f}; v.snare[9] = {0.42f, 0.58f}; v.snare[15] = {0.58f, 0.56f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.04f, (s % 4 == 2) ? 0.82f : 0.68f}; }
			for (int s = 1; s < 16; s += 2) { v.closedHat[s] = {0.54f, 0.58f}; }
			v.openHat[6] = {0.48f, 0.80f}; v.openHat[14] = {0.42f, 0.82f};
			for (int s = 0; s < 16; s += 2) { v.perc[s] = {0.34f, 0.66f}; }
		}

		// Var 1: Liquid / Jungle Syncopated
		{
			auto& v = t.variations[1];
			v.primarySnareKey = GmDrumKey::Snare;
			v.percKey = GmDrumKey::Rim;
			v.layerClapInChorus = false;
			v.kick[0] = {0.0f, 1.0f}; v.kick[6] = {0.44f, 0.82f}; v.kick[10] = {0.0f, 0.94f};
			v.snare[4] = {0.0f, 0.96f}; v.snare[12] = {0.0f, 0.96f};
			v.snare[7] = {0.28f, 0.56f}; v.snare[9] = {0.28f, 0.54f}; v.snare[14] = {0.64f, 0.60f};
			for (int s = 0; s < 16; ++s) { v.closedHat[s] = {(s % 2 == 0) ? 0.04f : 0.46f, (s % 4 == 2) ? 0.80f : 0.60f}; }
			v.openHat[2] = {0.40f, 0.76f}; v.openHat[14] = {0.32f, 0.80f};
			v.perc[3] = {0.36f, 0.64f}; v.perc[11] = {0.36f, 0.66f};
		}

		// Var 2: Neuro / Amen Stepping
		{
			auto& v = t.variations[2];
			v.primarySnareKey = GmDrumKey::Snare;
			v.percKey = GmDrumKey::Shaker;
			v.layerClapInChorus = true;
			v.kick[0] = {0.0f, 1.0f}; v.kick[2] = {0.24f, 0.88f};
			v.kick[10] = {0.0f, 0.96f}; v.kick[11] = {0.56f, 0.80f};
			v.snare[4] = {0.0f, 1.0f}; v.snare[12] = {0.0f, 0.98f};
			v.snare[7] = {0.24f, 0.58f}; v.snare[9] = {0.24f, 0.62f}; v.snare[15] = {0.42f, 0.64f};
			for (int s = 0; s < 16; s += 2) { v.closedHat[s] = {0.04f, 0.78f}; }
			for (int s = 1; s < 16; s += 2) { v.closedHat[s] = {0.38f, 0.58f}; }
			v.openHat[6] = {0.36f, 0.82f}; v.openHat[14] = {0.30f, 0.84f};
			for (int s = 0; s < 16; ++s) { v.perc[s] = {(s % 2 == 1) ? 0.48f : 0.30f, 0.62f}; }
		}
		return t;
	}();

	switch (style)
	{
		case GrooveStyle::House:     return kHouse;
		case GrooveStyle::HipHop:    return kHipHop;
		case GrooveStyle::Trap:      return kTrap;
		case GrooveStyle::Rock:      return kRock;
		case GrooveStyle::Breakbeat: return kBreakbeat;
		case GrooveStyle::Blues:     return kBlues;
		case GrooveStyle::Funk:      return kFunk;
		case GrooveStyle::DrumNBass: return kDrumNBass;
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
		getTemplate(GrooveStyle::Breakbeat).info,
		getTemplate(GrooveStyle::Blues).info,
		getTemplate(GrooveStyle::Funk).info,
		getTemplate(GrooveStyle::DrumNBass).info
	};
}

GrooveStyleInfo GrooveGenerator::styleInfo(GrooveStyle style)
{
	return getTemplate(style).info;
}

GrooveStyle GrooveGenerator::styleFromId(const QString& id, bool* found)
{
	const QString norm = id.trimmed().toLower();
	const auto all = styles();
	for (const auto& info : all)
	{
		if (info.id == norm)
		{
			if (found) { *found = true; }
			return info.style;
		}
	}
	for (const auto& info : all)
	{
		if (info.displayName.toLower().contains(norm))
		{
			if (found) { *found = true; }
			return info.style;
		}
	}
	if (norm == "edm" || norm == "four_on_the_floor") { if (found) { *found = true; } return GrooveStyle::House; }
	if (norm == "boom_bap" || norm == "boombap" || norm == "hip_hop") { if (found) { *found = true; } return GrooveStyle::HipHop; }
	if (norm == "dnb" || norm == "drum_and_bass" || norm == "drum_n_bass" || norm == "jungle" || norm == "liquid")
	{
		if (found) { *found = true; }
		return GrooveStyle::DrumNBass;
	}
	if (norm == "pop") { if (found) { *found = true; } return GrooveStyle::Rock; }
	if (norm == "shuffle" || norm == "chicago_blues" || norm == "12/8") { if (found) { *found = true; } return GrooveStyle::Blues; }
	if (norm == "disco" || norm == "pocket") { if (found) { *found = true; } return GrooveStyle::Funk; }

	if (found) { *found = false; }
	return GrooveStyle::House;
}

std::vector<GrooveSectionInfo> GrooveGenerator::sections()
{
	return {
		{ GrooveSection::Main,       QStringLiteral("main"),       QStringLiteral("Main / Verse"),        QStringLiteral("Balanced core groove with subtle A/B phrasing") },
		{ GrooveSection::Intro,      QStringLiteral("intro"),      QStringLiteral("Intro (Sparse)"),      QStringLiteral("Stripped-down opener with lighter velocity and rim accents") },
		{ GrooveSection::Chorus,     QStringLiteral("chorus"),     QStringLiteral("Chorus (High Energy)"),QStringLiteral("Downbeat crash, ride/open hats & layered snare/clap punch") },
		{ GrooveSection::Bridge,     QStringLiteral("bridge"),     QStringLiteral("Bridge (Half-Time)"),  QStringLiteral("Contrasting half-time / tom & ride pocket shift") },
		{ GrooveSection::Breakdown,  QStringLiteral("breakdown"),  QStringLiteral("Breakdown (Drop-out)"),QStringLiteral("Drops kick for tension while keeping pulsing hats & perc") },
		{ GrooveSection::Transition, QStringLiteral("transition"), QStringLiteral("Transition / Build"),  QStringLiteral("Style-specific snare riser, tom cascade, or stop-time fill") }
	};
}

GrooveSectionInfo GrooveGenerator::sectionInfo(GrooveSection section)
{
	for (const auto& info : sections())
	{
		if (info.section == section) { return info; }
	}
	return sections().front();
}

GrooveSection GrooveGenerator::sectionFromId(const QString& id, bool* found)
{
	const QString norm = id.trimmed().toLower();
	for (const auto& info : sections())
	{
		if (info.id == norm || info.displayName.toLower().contains(norm))
		{
			if (found) { *found = true; }
			return info.section;
		}
	}
	if (norm == "verse") { if (found) { *found = true; } return GrooveSection::Main; }
	if (norm == "fill" || norm == "buildup" || norm == "build" || norm == "riser")
	{
		if (found) { *found = true; }
		return GrooveSection::Transition;
	}
	if (found) { *found = false; }
	return GrooveSection::Main;
}

int GrooveGenerator::remapKeyForDrumRack(int gmKey)
{
	// Align GM drum keys to OpenLoops DrumRack's 16 sequential pads (36..51)
	switch (gmKey)
	{
		case GmDrumKey::Kick:       return 36; // Pad 01: Kick
		case GmDrumKey::Rim:        return 37; // Pad 02: Rim
		case GmDrumKey::Snare:      return 38; // Pad 03: Snare
		case GmDrumKey::Clap:       return 39; // Pad 04: Clap
		case GmDrumKey::GhostSnare: return 40; // Pad 05: Alt / Ghost Snare
		case GmDrumKey::LowTom:     return 41; // Pad 06: Low Tom
		case GmDrumKey::ClosedHat:  return 42; // Pad 07: Closed Hat
		case GmDrumKey::MidTom:     return 43; // Pad 08: Mid Tom
		case GmDrumKey::PedalHat:   return 44; // Pad 09: Pedal Hat
		case GmDrumKey::HighTom:    return 45; // Pad 10: High Tom
		case GmDrumKey::OpenHat:    return 46; // Pad 11: Open Hat
		case GmDrumKey::Crash:      return 48; // Pad 13: Crash
		case GmDrumKey::Shaker:     return 49; // Pad 14: Shaker
		case GmDrumKey::Ride:       return 50; // Pad 15: Ride
		default:                    return gmKey;
	}
}

int GrooveGenerator::starterKitIndexForStyle(GrooveStyle style)
{
	switch (style)
	{
		case GrooveStyle::House:
		case GrooveStyle::Trap:
		case GrooveStyle::Breakbeat:
			return 0; // Electronic
		case GrooveStyle::Rock:
		case GrooveStyle::Blues:
		case GrooveStyle::Funk:
			return 1; // Acoustic
		case GrooveStyle::HipHop:
			return 2; // Hip-Hop / Lo-Fi
		case GrooveStyle::DrumNBass:
			return 3; // Jungle / DnB (pitched breakbeat mix)
	}
	return 0;
}

InstrumentTrack* GrooveGenerator::createPatternDrumRackTrack(PatternStore* patternStore, GrooveStyle style)
{
	if (!patternStore) { return nullptr; }

	if (patternStore->numOfPatterns() == 0)
	{
		if (auto* song = Engine::getSong())
		{
			song->addPatternTrack();
		}
	}

	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, patternStore));
	if (!track) { return nullptr; }

	track->loadInstrument(QStringLiteral("drumrack"));

	const auto info = styleInfo(style);
	track->setName(QStringLiteral("%1 DrumRack").arg(info.displayName));
	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}
	return track;
}

InstrumentTrack* GrooveGenerator::createDrumRackTrack(GrooveStyle style)
{
	auto* song = Engine::getSong();
	if (!song) { return nullptr; }

	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
	if (!track) { return nullptr; }

	track->loadInstrument(QStringLiteral("drumrack"));

	const auto info = styleInfo(style);
	track->setName(QStringLiteral("%1 DrumRack").arg(info.displayName));
	return track;
}

GrooveCodePattern GrooveGenerator::generateCodePattern(const GrooveParams& params)
{
	GrooveCodePattern out;
	const int bars = std::clamp(params.bars, 1, 2);
	out.bars = bars;
	out.rateMode = 5; // 1 Bar Cycle (uses <bar1 bar2> alternation when 2 bars differ)
	out.swingPct = std::clamp(params.swing * 100.0f, 0.0f, 75.0f);

	const float inten = std::clamp(params.intensity, 0.0f, 1.0f);
	const int hiVel = std::clamp(static_cast<int>(std::lround(72.0f + inten * 62.0f)), 55, 140);
	const int midVel = std::clamp(static_cast<int>(std::lround(hiVel * 0.78f)), 40, 120);
	const int ghostVel = std::clamp(static_cast<int>(std::lround(hiVel * 0.46f)), 28, 78);

	// Dedicated PS1 Jungle / Atmospheric DnB </> generator (Gran Turismo / Ape Escape / Wipeout)
	if (params.style == GrooveStyle::DrumNBass)
	{
		const float c = std::clamp(params.complexity, 0.0f, 1.0f);
		const uint32_t seedIdx = (params.seed == 0 ? 0u : (params.seed - 1u)) % 3u;
		// Accent anchors: Beat 1 (bd), Beat 2 (sd), Beat 3.5 (2-step bd), Beat 4 (sd);
		// soft ghost velocity on steps 7, 9, and 15 where sd2 ghost snares sit.
		out.vel = QStringLiteral("[%1 %2] [%1 %2 %2 %3] [%2 %3 %1 %2] [%1 %2 %2 %3]")
			.arg(hiVel).arg(midVel).arg(ghostVel);

		QStringList layers;
		const bool isIntro = (params.section == GrooveSection::Intro);
		const bool isChorus = (params.section == GrooveSection::Chorus);
		const bool isBridge = (params.section == GrooveSection::Bridge);
		const bool isBreakdown = (params.section == GrooveSection::Breakdown);
		const bool isTransition = (params.section == GrooveSection::Transition);

		// 1. Kick layer (classic 2-step & Amen/Think syncopated kick)
		if (params.enableKick && !isBreakdown)
		{
			if (isTransition)
			{
				layers.append(QStringLiteral("bd ~ [~ ~ bd ~] <~ [bd ~ bd ~]>"));
			}
			else if (isBridge)
			{
				// Half-time PS1 atmospheric break
				layers.append(QStringLiteral("bd ~ ~ <~ [~ ~ bd ~]>"));
			}
			else if (seedIdx == 0)
			{
				// Gran Turismo / Liquid Roller (2-step with bar-2 syncopated pickup)
				if (c < 0.35f)
				{
					layers.append(QStringLiteral("bd ~ [~ ~ bd ~] ~"));
				}
				else if (c < 0.70f)
				{
					layers.append(QStringLiteral("bd ~ [~ ~ bd ~] <~ [~ ~ ~ bd]>"));
				}
				else
				{
					layers.append(QStringLiteral("[bd ~ bd ~] ~ [~ ~ bd ~] <~ [~ bd ~ ~]>"));
				}
			}
			else if (seedIdx == 1)
			{
				// Ape Escape / Think-Break Jungle
				if (c < 0.40f)
				{
					layers.append(QStringLiteral("bd ~ [~ ~ bd ~] ~"));
				}
				else
				{
					layers.append(QStringLiteral("bd <~ [~ ~ bd ~]> [~ ~ bd ~] <~ [~ bd ~ ~]>"));
				}
			}
			else
			{
				// Wipeout / Amen Techstep
				if (c < 0.45f)
				{
					layers.append(QStringLiteral("[bd ~ bd ~] ~ [~ ~ bd ~] ~"));
				}
				else
				{
					layers.append(QStringLiteral("[bd ~ bd ~] ~ [~ ~ bd bd] <~ [~ ~ bd ~]>"));
				}
			}
		}

		// 2. Snare + Ghost-Snare Shuffle layer (the heart of PS1 Jungle/DnB!)
		if (params.enableSnare)
		{
			if (isTransition)
			{
				layers.append(QStringLiteral("~ sd ~ <[sd ~ sd2 sd] [sd*4]>"));
			}
			else if (isIntro || isBreakdown)
			{
				layers.append(QStringLiteral("~ [sd ~ ~ sd2] [~ sd2 ~ ~] <[sd ~ ~ ~] [~ ~ sd ~]>"));
			}
			else if (isBridge)
			{
				layers.append(QStringLiteral("~ ~ sd <[~ ~ ~ sd2] [sd2 ~ sd ~]>"));
			}
			else if (seedIdx == 0)
			{
				// Liquid Roller: crisp snare + classic steps 7/9/15 ghost roll + Amen bar-2 skip
				if (c < 0.35f)
				{
					layers.append(QStringLiteral("~ sd ~ sd"));
				}
				else if (c < 0.70f)
				{
					layers.append(QStringLiteral("~ [sd ~ ~ sd2] [~ sd2 ~ ~] <sd [~ ~ sd sd2]>"));
				}
				else
				{
					layers.append(QStringLiteral("~ [sd ~ ~ sd2] [~ sd2 ~ sd2] <[sd ~ ~ sd2] [~ sd2 sd [sd2 sd]]>"));
				}
			}
			else if (seedIdx == 1)
			{
				// Think-Break Jungle: busy rolling ghost snares + rim accents
				if (c < 0.40f)
				{
					layers.append(QStringLiteral("~ [sd ~ ~ sd2] [~ sd2 ~ ~] sd"));
				}
				else
				{
					layers.append(QStringLiteral("[~ ~ ~ sd2] [sd ~ ~ sd2] [~ sd2 ~ ~] <[sd ~ ~ sd2] [sd ~ sd2 sd]>"));
				}
			}
			else
			{
				// Amen Techstep: displaced bar-2 snare & rapid chop fill
				if (c < 0.40f)
				{
					layers.append(QStringLiteral("~ sd [~ sd2 ~ ~] <sd [~ ~ sd ~]>"));
				}
				else
				{
					layers.append(QStringLiteral("~ [sd ~ ~ sd2] [~ sd2 ~ ~] <[~ ~ sd ~] [sd ~ sd2 [sd*2]]>"));
				}
			}
		}

		// 3. Hats & Driving Ride Cymbal layer (PS1 DnB loves 8th/16th ride + crisp hats)
		if (params.enableHats)
		{
			if (isChorus || (seedIdx == 0 && c >= 0.45f) || (seedIdx == 2 && c >= 0.60f))
			{
				// Driving PS1 Jungle Ride + Open Hat accent
				const QString bar0Lead = isChorus ? QStringLiteral("<cr rd>") : QStringLiteral("rd");
				layers.append(QStringLiteral("[%1 rd] rd*2 rd*2 <[rd oh] [rd*2]>").arg(bar0Lead));
			}
			else if (c < 0.35f)
			{
				layers.append(QStringLiteral("hh*2 hh*2 hh*2 [hh oh]"));
			}
			else
			{
				layers.append(QStringLiteral("hh*2 [hh hh hh oh] hh*2 <[hh*4] [hh*2 oh hh]>"));
			}
		}

		// 4. Percussion / Shaker / Rim layer (uses balanced Bank A sh/rs + Bank D swp for transitions)
		if (params.enablePerc)
		{
			if (isTransition)
			{
				layers.append(QStringLiteral("<swp ~> ~ ~ [~ sh sh sh]"));
			}
			else if (c >= 0.35f)
			{
				if (seedIdx == 1)
				{
					layers.append(QStringLiteral("sh*2 [sh ~ rs sh] sh*2 <[sh*2] [sh*4]>"));
				}
				else if (isChorus || c >= 0.65f)
				{
					layers.append(QStringLiteral("sh*2 sh*2 sh*2 <[sh*2] [sh*4]>"));
				}
				else
				{
					layers.append(QStringLiteral("~ [~ rs] ~ <~ [~ sh]>"));
				}
			}
		}

		out.notes = layers.isEmpty() ? QStringLiteral("bd ~ [~ ~ bd ~] ~ | ~ sd ~ sd") : layers.join(QStringLiteral(" | "));
		return out;
	}

	out.vel = QStringLiteral("%1 %2 %3 %4").arg(hiVel).arg(midVel).arg(hiVel).arg(ghostVel);

	GrooveParams cleanParams = params;
	cleanParams.bars = bars;
	cleanParams.swing = 0.0f;    // Swing is handled natively by MidiFx patternSwing
	cleanParams.humanize = 0.0f; // Keep quantized slots clean for readable text notation
	cleanParams.drumRackMapping = true;

	const auto notes = generate(cleanParams);

	auto mnemonicForDrumRackKey = [](int key) -> QString {
		switch (key)
		{
			case 36: return QStringLiteral("bd");
			case 37: return QStringLiteral("rs");
			case 38: return QStringLiteral("sd");
			case 39: return QStringLiteral("cp");
			case 40: return QStringLiteral("sd2");
			case 41: return QStringLiteral("lt");
			case 42: return QStringLiteral("hh");
			case 43: return QStringLiteral("mt");
			case 44: return QStringLiteral("ph");
			case 45: return QStringLiteral("ht");
			case 46: return QStringLiteral("oh");
			case 47: return QStringLiteral("cl");
			case 48: return QStringLiteral("cr");
			case 49: return QStringLiteral("sh");
			case 50: return QStringLiteral("rd");
			case 51: return QStringLiteral("fx");
			default: return QStringLiteral("cl");
		}
	};

	// 4 clean parallel layers: 0=Kick, 1=Snare/Clap, 2=Hats/Cymbals, 3=Perc/Toms
	auto layerForKey = [](int key) -> int {
		if (key == 36) { return 0; }
		if (key == 38 || key == 39 || key == 40) { return 1; }
		if (key == 42 || key == 44 || key == 46 || key == 48 || key == 50) { return 2; }
		return 3;
	};

	// grid[layer][bar][step16]
	std::array<std::array<std::array<QString, 16>, 2>, 4> grid{};
	std::array<std::array<std::array<int, 16>, 2>, 4> gridVol{};

	for (const GrooveNote& gn : notes)
	{
		const int stepAbs = std::clamp(static_cast<int>(std::lround(static_cast<double>(gn.startTick) / 12.0)), 0, bars * 16 - 1);
		const int b = stepAbs / 16;
		const int s = stepAbs % 16;
		const int lyr = layerForKey(gn.key);
		if (b >= 0 && b < bars && gn.volume >= gridVol[lyr][b][s])
		{
			grid[lyr][b][s] = mnemonicForDrumRackKey(gn.key);
			gridVol[lyr][b][s] = gn.volume;
		}
	}

	auto formatBeat = [](const std::array<QString, 16>& barSlots, int beatIdx) -> QString {
		const int o = beatIdx * 4;
		const QString& s0 = barSlots[o];
		const QString& s1 = barSlots[o + 1];
		const QString& s2 = barSlots[o + 2];
		const QString& s3 = barSlots[o + 3];

		if (s0.isEmpty() && s1.isEmpty() && s2.isEmpty() && s3.isEmpty())
		{
			return QStringLiteral("~");
		}
		if (!s0.isEmpty() && s1.isEmpty() && s2.isEmpty() && s3.isEmpty())
		{
			return s0;
		}
		if (!s0.isEmpty() && s0 == s1 && s0 == s2 && s0 == s3)
		{
			return s0 + QStringLiteral("*4");
		}
		if (!s0.isEmpty() && s1.isEmpty() && s0 == s2 && s3.isEmpty())
		{
			return s0 + QStringLiteral("*2");
		}
		if (s1.isEmpty() && s3.isEmpty())
		{
			return QStringLiteral("[%1 %2]")
				.arg(s0.isEmpty() ? QStringLiteral("~") : s0)
				.arg(s2.isEmpty() ? QStringLiteral("~") : s2);
		}
		return QStringLiteral("[%1 %2 %3 %4]")
			.arg(s0.isEmpty() ? QStringLiteral("~") : s0)
			.arg(s1.isEmpty() ? QStringLiteral("~") : s1)
			.arg(s2.isEmpty() ? QStringLiteral("~") : s2)
			.arg(s3.isEmpty() ? QStringLiteral("~") : s3);
	};

	QStringList layers;
	for (int lyr = 0; lyr < 4; ++lyr)
	{
		bool anyHit = false;
		for (int b = 0; b < bars && !anyHit; ++b)
		{
			for (int s = 0; s < 16; ++s)
			{
				if (!grid[lyr][b][s].isEmpty()) { anyHit = true; break; }
			}
		}
		if (!anyHit) { continue; }

		QStringList beats;
		for (int beat = 0; beat < 4; ++beat)
		{
			const QString b0 = formatBeat(grid[lyr][0], beat);
			if (bars >= 2)
			{
				const QString b1 = formatBeat(grid[lyr][1], beat);
				if (b0 == b1)
				{
					beats.append(b0);
				}
				else
				{
					beats.append(QStringLiteral("<%1 %2>").arg(b0, b1));
				}
			}
			else
			{
				beats.append(b0);
			}
		}
		layers.append(beats.join(QLatin1Char(' ')));
	}

	out.notes = layers.isEmpty() ? QStringLiteral("bd ~ sd ~") : layers.join(QStringLiteral(" | "));
	return out;
}

bool GrooveGenerator::applyCodeToPatternDrumRack(
	PatternStore* patternStore,
	int patternIndex,
	InstrumentTrack* track,
	const GrooveParams& params,
	const QString& overrideNotes)
{
	if (!patternStore || !track || patternIndex < 0) { return false; }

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

	if (patternIndex >= track->numOfClips())
	{
		track->createClipsForPattern(patternIndex);
	}
	auto* clip = dynamic_cast<MidiClip*>(track->getClip(patternIndex));
	if (!clip) { return false; }

	const GrooveCodePattern generated = generateCodePattern(params);
	const QString notesText = overrideNotes.trimmed().isEmpty() ? generated.notes : overrideNotes.trimmed();

	MidiFxDeviceConfig cfg = clip->codeConfig();
	cfg.type = MidiFxType::Pattern;
	cfg.patternNotes = notesText;
	cfg.patternDur = QStringLiteral("1");
	cfg.patternOct = QStringLiteral("0");
	cfg.patternVel = generated.vel;
	cfg.patternRate = generated.rateMode;
	cfg.patternScale = 13; // Chromatic / Drums
	cfg.patternBaseOctave = 2; // C2 (MIDI 36)
	cfg.patternSwing = generated.swingPct;
	cfg.patternGate = 80.0f;

	clip->setCodeMode(true);
	clip->setCodeConfig(cfg, true);
	patternStore->updatePatternTrack(clip);

	if (auto* song = Engine::getSong())
	{
		song->updateLength();
		song->setModified();
	}
	return clip->codeDiagnostics().valid;
}

int GrooveGenerator::applyToPatternDrumRack(
	PatternStore* patternStore,
	int patternIndex,
	InstrumentTrack* track,
	const GrooveParams& params)
{
	if (!patternStore || !track || patternIndex < 0) { return 0; }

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

	if (patternIndex >= track->numOfClips())
	{
		track->createClipsForPattern(patternIndex);
	}
	auto* clip = dynamic_cast<MidiClip*>(track->getClip(patternIndex));
	if (!clip) { return 0; }

	const int bars = std::clamp(params.bars, 1, 8);
	const TimePos clipLen(bars * kTicksPerBar);

	clip->clearNotes();

	GrooveParams effectiveParams = params;
	if (Instrument* inst = track->instrument(); inst && inst->descriptor() && inst->descriptor()->name)
	{
		if (QLatin1String(inst->descriptor()->name) == QLatin1String("drumrack"))
		{
			effectiveParams.drumRackMapping = true;
		}
	}

	const auto generated = generate(effectiveParams);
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

	clip->changeLength(clipLen);
	clip->rearrangeAllNotes();
	patternStore->updatePatternTrack(clip);

	if (auto* song = Engine::getSong())
	{
		song->updateLength();
		song->setModified();
	}

	return static_cast<int>(generated.size());
}

std::vector<GrooveNote> GrooveGenerator::generate(const GrooveParams& params)
{
	const StyleTemplate& tmpl = getTemplate(params.style);
	const uint32_t effectiveSeed = params.seed == 0 ? 1u : params.seed;
	const size_t varIndex = static_cast<size_t>((effectiveSeed - 1u) % tmpl.variations.size());
	GrooveVariation var = tmpl.variations[varIndex];

	float complexity = std::clamp(params.complexity, 0.0f, 1.0f);
	float intensity = std::clamp(params.intensity, 0.0f, 1.0f);
	const float swing = std::clamp(params.swing, 0.0f, 0.6f);
	const float humanize = std::clamp(params.humanize, 0.0f, 1.0f);
	const float fillAmount = std::clamp(params.fillAmount, 0.0f, 1.0f);
	const int bars = std::clamp(params.bars, 1, 8);
	const int totalTicks = bars * kTicksPerBar;

	// Apply section-level energy & density shaping
	if (params.section == GrooveSection::Intro)
	{
		complexity *= 0.55f;
		intensity *= 0.75f;
	}
	else if (params.section == GrooveSection::Chorus)
	{
		complexity = std::min(1.0f, complexity + 0.14f);
		intensity = std::min(1.0f, intensity + 0.14f);
	}
	else if (params.section == GrooveSection::Breakdown)
	{
		complexity = std::max(0.25f, complexity * 0.78f);
		intensity *= 0.82f;
	}

	Rng rng(effectiveSeed ^ (static_cast<uint32_t>(params.style) * 7919u) ^ (static_cast<uint32_t>(params.section) * 104729u));

	// Seeded structural mutations for seed >= 4 so every Mutate click produces a fresh rhythmic twist
	if (effectiveSeed >= 4u)
	{
		const int steps = var.stepsPerBar;
		const int altKickStep = (steps == 12)
			? ((rng.nextU32() % 2 == 0) ? 5 : 8)
			: (std::array<int, 4>{2, 6, 11, 14}[rng.nextU32() % 4]);
		var.kick[altKickStep] = {0.20f, 0.78f};

		const int altGhostStep = (steps == 12)
			? ((rng.nextU32() % 2 == 0) ? 2 : 8)
			: (std::array<int, 4>{3, 7, 9, 15}[rng.nextU32() % 4]);
		if (var.snare[altGhostStep].threshold > 1.0f)
		{
			var.snare[altGhostStep] = {0.28f, 0.42f};
		}
	}

	const float baseVol = 48.0f + intensity * 96.0f;
	const int stepsPerBar = var.stepsPerBar;
	const int stepTicks = (stepsPerBar == 12) ? kTicksPerTriplet8 : kTicksPer16th;

	std::vector<GrooveNote> notes;
	notes.reserve(static_cast<size_t>(bars) * 36);

	auto emitHit = [&](int gmKey, int baseTick, int stepIdx, int lengthTicks, float accent, int basePan, bool allowSwing) {
		int tick = baseTick;
		if (allowSwing && stepsPerBar == 16 && (stepIdx % 2 == 1))
		{
			tick += static_cast<int>(std::lround(swing * static_cast<float>(kTicksPer16th) * 0.5f));
		}
		if (humanize > 0.0f)
		{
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
		const int mappedKey = params.drumRackMapping ? remapKeyForDrumRack(gmKey) : gmKey;
		notes.push_back(GrooveNote{mappedKey, tick, std::max(4, lengthTicks), finalVol, finalPan});
	};

	auto emitStyleFill = [&](int barStart, int fillStartStep, int fillSteps, float strength) {
		const bool isElectronic = (params.style == GrooveStyle::House
			|| params.style == GrooveStyle::Trap
			|| params.style == GrooveStyle::DrumNBass);

		if (isElectronic)
		{
			// Rising snare/clap build-up with beat-4 dramatic breath on final 16th when high strength
			const int snareKey = var.primarySnareKey;
			for (int i = 0; i < fillSteps; ++i)
			{
				const int step = fillStartStep + i;
				const int tick = barStart + step * stepTicks;
				const float progress = static_cast<float>(i + 1) / static_cast<float>(std::max(1, fillSteps));
				if (params.enableSnare)
				{
					emitHit(snareKey, tick, step, stepTicks, 0.52f + 0.48f * progress, 0, false);
					if (strength >= 0.55f && i >= fillSteps - 2)
					{
						emitHit(snareKey, tick + stepTicks / 2, step, std::max(4, stepTicks / 2),
							0.72f + 0.28f * progress, 0, false);
					}
				}
				if (params.enableKick && i == 0)
				{
					emitHit(GmDrumKey::Kick, tick, step, stepTicks, 0.90f, 0, false);
				}
			}
			return;
		}

		if (params.style == GrooveStyle::HipHop)
		{
			// Stop-time beat-4 breath + swung pickup flam
			const int firstTick = barStart + fillStartStep * stepTicks;
			if (params.enableSnare)
			{
				emitHit(GmDrumKey::Snare, firstTick, fillStartStep, stepTicks, 0.94f, 0, true);
			}
			if (fillSteps >= 3 && strength >= 0.35f)
			{
				const int pickStep = fillStartStep + fillSteps - 2;
				const int lastStep = fillStartStep + fillSteps - 1;
				if (params.enableKick)
				{
					emitHit(GmDrumKey::Kick, barStart + pickStep * stepTicks, pickStep, stepTicks, 0.82f, 0, true);
				}
				if (params.enableSnare)
				{
					emitHit(GmDrumKey::GhostSnare, barStart + lastStep * stepTicks, lastStep, stepTicks, 0.78f, 0, true);
				}
			}
			return;
		}

		// Rock, Blues, Funk, Breakbeat: Descending tom cascade + snare pickup
		const std::array<int, 4> tomOrder = {
			GmDrumKey::HighTom, GmDrumKey::MidTom, GmDrumKey::LowTom, GmDrumKey::Snare
		};
		for (int i = 0; i < fillSteps; ++i)
		{
			const int step = fillStartStep + i;
			const int tick = barStart + step * stepTicks;
			const float progress = static_cast<float>(i + 1) / static_cast<float>(std::max(1, fillSteps));
			const float stepThresh = (i == 0) ? 0.10f : (i == fillSteps - 1 ? 0.45f : 0.25f);
			if (strength < stepThresh) { continue; }

			const int key = tomOrder[static_cast<size_t>((i * 4) / std::max(1, fillSteps)) % 4];
			const int pan = (key == GmDrumKey::HighTom) ? -24 : (key == GmDrumKey::MidTom ? 8 : (key == GmDrumKey::LowTom ? 24 : 0));
			if ((key == GmDrumKey::Snare && params.enableSnare) || (key != GmDrumKey::Snare && params.enablePerc))
			{
				emitHit(key, tick, step, stepTicks, 0.72f + 0.28f * progress, pan, true);
			}
			else if (params.enableSnare)
			{
				emitHit(GmDrumKey::Snare, tick, step, stepTicks, 0.76f + 0.24f * progress, 0, true);
			}

			if (i == fillSteps - 1 && strength >= 0.72f && params.enableSnare)
			{
				emitHit(GmDrumKey::Snare, tick + stepTicks / 2, step, std::max(4, stepTicks / 2), 0.94f, 0, false);
			}
		}
	};

	// Dedicated Transition / Build-Up section mode
	if (params.section == GrooveSection::Transition)
	{
		const bool isElectronic = (params.style == GrooveStyle::House
			|| params.style == GrooveStyle::Trap
			|| params.style == GrooveStyle::DrumNBass);

		for (int bar = 0; bar < bars; ++bar)
		{
			const int barStart = bar * kTicksPerBar;
			const bool isLastBar = (bar == bars - 1);

			if (isElectronic)
			{
				// Classic EDM/Trap/Reggaeton build: 8ths on earlier bars -> 16ths -> 32nds with beat-4 cut
				const int stride = isLastBar ? 1 : 2;
				const int cutStep = isLastBar ? (stepsPerBar - 2) : stepsPerBar;
				for (int step = 0; step < cutStep; step += stride)
				{
					const float progress = static_cast<float>(bar * stepsPerBar + step)
						/ static_cast<float>(std::max(1, bars * stepsPerBar));
					const int tick = barStart + step * stepTicks;
					if (params.enableSnare)
					{
						emitHit(var.primarySnareKey, tick, step, stepTicks, 0.45f + 0.55f * progress, 0, false);
						if (isLastBar && step >= stepsPerBar / 2)
						{
							emitHit(var.primarySnareKey, tick + stepTicks / 2, step, std::max(4, stepTicks / 2),
								0.60f + 0.40f * progress, 0, false);
						}
					}
					if (params.enableKick && (step % (stepsPerBar / 4) == 0) && (!isLastBar || step < stepsPerBar / 2))
					{
						emitHit(GmDrumKey::Kick, tick, step, stepTicks, 0.85f, 0, false);
					}
					if (params.enableHats && step == 0 && bar == 0)
					{
						emitHit(GmDrumKey::Crash, tick, 0, stepTicks * 4, 0.82f, -15, false);
					}
				}
			}
			else
			{
				// Acoustic / Breakbeat / Blues / Hip-Hop transition: half bar groove + extended half-bar fill
				const int fillStart = isLastBar ? (stepsPerBar / 2) : (stepsPerBar - stepsPerBar / 4);
				for (int step = 0; step < fillStart; ++step)
				{
					const int tick = barStart + step * stepTicks;
					if (params.enableKick && var.kick[step].threshold <= complexity)
					{
						emitHit(GmDrumKey::Kick, tick, step, stepTicks, var.kick[step].accent, 0, true);
					}
					if (params.enableSnare && var.snare[step].threshold <= complexity)
					{
						emitHit(var.primarySnareKey, tick, step, stepTicks, var.snare[step].accent, 0, true);
					}
					if (params.enableHats && var.closedHat[step].threshold <= complexity)
					{
						emitHit(var.primaryHatKey, tick, step, stepTicks, var.closedHat[step].accent, 16, true);
					}
				}
				emitStyleFill(barStart, fillStart, stepsPerBar - fillStart, std::max(0.65f, fillAmount));
			}
		}

		std::stable_sort(notes.begin(), notes.end(), [](const GrooveNote& a, const GrooveNote& b) {
			if (a.startTick != b.startTick) { return a.startTick < b.startTick; }
			return a.key < b.key;
		});
		return notes;
	}

	// Standard section generation (Main, Intro, Chorus, Bridge, Breakdown)
	for (int bar = 0; bar < bars; ++bar)
	{
		const int barStart = bar * kTicksPerBar;
		const bool isLastBar = (bar == bars - 1);
		const bool isBBar = (bar % 2 == 1);
		const bool doFill = isLastBar && fillAmount > 0.05f && params.section != GrooveSection::Intro;
		const int fillStartStep = (stepsPerBar == 12) ? 9 : 12;

		// Downbeat crash on Chorus (always) or high-intensity Main/Bridge
		const bool emitCrash = params.enableHats && bar == 0
			&& (params.section == GrooveSection::Chorus
				|| (params.section == GrooveSection::Main && var.crashOnDownbeat && intensity >= 0.65f));
		if (emitCrash)
		{
			emitHit(GmDrumKey::Crash, barStart, 0, stepTicks * 4, 0.90f, -15, false);
		}

		for (int step = 0; step < stepsPerBar; ++step)
		{
			const int stepTick = barStart + step * stepTicks;
			const bool inFillZone = doFill && (step >= fillStartStep);
			if (inFillZone) { continue; }

			const float seedNudge = (bar > 0) ? (rng.nextSigned() * 0.08f) : 0.0f;

			// Bridge section overrides: contrasting half-time + tom/ride pocket
			if (params.section == GrooveSection::Bridge)
			{
				const int halfStep = stepsPerBar / 2; // step 8 (16th) or step 6 (12/8)
				if (params.enableKick && (step == 0 || (isBBar && step == halfStep - 2)))
				{
					emitHit(GmDrumKey::Kick, stepTick, step, stepTicks, (step == 0) ? 0.96f : 0.78f, 0, true);
				}
				if (params.enableSnare && step == halfStep)
				{
					emitHit(GmDrumKey::Snare, stepTick, step, stepTicks, 0.96f, 0, true);
				}
				if (params.enablePerc && (step == halfStep / 2 || (complexity >= 0.45f && step == halfStep + halfStep / 2)))
				{
					const int tomKey = (step < halfStep) ? GmDrumKey::LowTom : GmDrumKey::MidTom;
					emitHit(tomKey, stepTick, step, stepTicks, 0.72f, (step < halfStep) ? 20 : -12, true);
				}
				if (params.enableHats)
				{
					const auto& ch = var.closedHat[step];
					if (ch.threshold <= 1.0f && complexity >= ch.threshold)
					{
						emitHit(GmDrumKey::Ride, stepTick, step, stepTicks, ch.accent * 0.86f, 18, true);
					}
				}
				continue;
			}

			// 1. Kick (dropped on even bars in Breakdown for tension)
			const bool muteKickForBreakdown = (params.section == GrooveSection::Breakdown) && (bar % 2 == 0);
			if (params.enableKick && !muteKickForBreakdown)
			{
				const auto& sp = var.kick[step];
				bool fire = (sp.threshold <= 1.0f && (complexity + (sp.threshold > 0.0f ? seedNudge : 0.0f)) >= sp.threshold);
				// A/B bar phrasing: add tasteful pickup kick near end of B-bar
				if (!fire && isBBar && !isLastBar && complexity >= 0.40f
					&& ((stepsPerBar == 16 && step == 14) || (stepsPerBar == 12 && step == 11)))
				{
					fire = true;
					emitHit(GmDrumKey::Kick, stepTick, step, stepTicks, 0.74f, 0, true);
				}
				else if (fire)
				{
					emitHit(GmDrumKey::Kick, stepTick, step, stepTicks, sp.accent, 0, true);
				}
			}

			// 2. Snare / Clap / Rim
			if (params.enableSnare)
			{
				const auto& sp = var.snare[step];
				if (sp.threshold <= 1.0f && (complexity + (sp.threshold > 0.0f ? seedNudge : 0.0f)) >= sp.threshold)
				{
					int snareKey = var.primarySnareKey;
					if (params.section == GrooveSection::Intro && intensity < 0.55f)
					{
						snareKey = GmDrumKey::Rim;
					}
					else if (sp.accent <= 0.48f)
					{
						snareKey = GmDrumKey::GhostSnare;
					}
					emitHit(snareKey, stepTick, step, stepTicks, sp.accent, 0, true);

					// Chorus clap+snare layering on strong backbeats
					if (params.section == GrooveSection::Chorus && var.layerClapInChorus && sp.accent >= 0.85f)
					{
						const int layerKey = (snareKey == GmDrumKey::Clap) ? GmDrumKey::Snare : GmDrumKey::Clap;
						emitHit(layerKey, stepTick, step, stepTicks, sp.accent * 0.78f, 6, true);
					}
				}
			}

			// 3. Hi-Hats / Ride
			if (params.enableHats)
			{
				const auto& oh = var.openHat[step];
				const bool bBarOpenLift = isBBar && !isLastBar && complexity >= 0.35f
					&& ((stepsPerBar == 16 && step == 14) || (stepsPerBar == 12 && step == 11));
				const bool fireOpen = bBarOpenLift
					|| ((oh.threshold <= 1.0f)
						&& (complexity >= oh.threshold)
						&& (intensity >= 0.35f || params.style == GrooveStyle::House || params.section == GrooveSection::Chorus));

				if (fireOpen && !(params.section == GrooveSection::Chorus && var.useRideInChorus))
				{
					const float acc = (oh.threshold <= 1.0f) ? oh.accent : 0.76f;
					emitHit(GmDrumKey::OpenHat, stepTick, step, stepTicks * 2, acc, 18, true);
				}
				else
				{
					const auto& ch = var.closedHat[step];
					if (ch.threshold <= 1.0f && (complexity + (ch.threshold > 0.0f ? seedNudge : 0.0f)) >= ch.threshold)
					{
						const int hatKey = (params.section == GrooveSection::Chorus && var.useRideInChorus)
							? GmDrumKey::Ride
							: var.primaryHatKey;
						emitHit(hatKey, stepTick, step, stepTicks, ch.accent, 16, true);

						// Signature Trap 32nd-note hi-hat rolls
						if (var.trapHatRolls && stepsPerBar == 16 && complexity >= 0.45f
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

			// 4. Percussion / Rim / Shaker accents
			if (params.enablePerc)
			{
				const auto& pc = var.perc[step];
				if (pc.threshold <= 1.0f && (complexity + seedNudge) >= pc.threshold)
				{
					const int pan = (step % 4 < 2) ? -25 : 25;
					emitHit(var.percKey, stepTick, step, stepTicks, pc.accent, pan, true);
				}
			}
		}

		// 5. Style-specific bar-end fill on the final bar
		if (doFill)
		{
			emitStyleFill(barStart, fillStartStep, stepsPerBar - fillStartStep, fillAmount);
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

	// Auto-detect DrumRack instrument and remap GM keys to its 16-pad layout (36..51)
	GrooveParams effectiveParams = params;
	if (Instrument* inst = track->instrument(); inst && inst->descriptor() && inst->descriptor()->name)
	{
		if (QLatin1String(inst->descriptor()->name) == QLatin1String("drumrack"))
		{
			effectiveParams.drumRackMapping = true;
		}
	}

	const auto generated = generate(effectiveParams);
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
					{ DrumRole::Snare,     QStringLiteral("Snare (Electro)"),   QStringLiteral("drums/snare04.ogg") },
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
		case GrooveStyle::Blues:
			return DrumKitPreset{
				GrooveStyle::Blues,
				QStringLiteral("Blues Acoustic Kit"),
				QStringLiteral("Acoustic"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Acoustic)"),   QStringLiteral("drums/bassdrum_acoustic01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Acoustic)"),  QStringLiteral("drums/snare_acoustic01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Ride / Hat"),        QStringLiteral("drums/ride01.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened01.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Sidestick / Tom"),   QStringLiteral("drums/sidestick01.ogg") }
				}}
			};
		case GrooveStyle::Funk:
			return DrumKitPreset{
				GrooveStyle::Funk,
				QStringLiteral("Funk Pocket Kit"),
				QStringLiteral("Acoustic"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Tight)"),      QStringLiteral("drums/kick01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Crisp)"),     QStringLiteral("drums/snare01.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed02.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened01.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Shaker / Rim"),      QStringLiteral("drums/shaker01.ogg") }
				}}
			};
		case GrooveStyle::DrumNBass:
			return DrumKitPreset{
				GrooveStyle::DrumNBass,
				QStringLiteral("Drum & Bass Kit"),
				QStringLiteral("Electronic"),
				{{
					{ DrumRole::Kick,      QStringLiteral("Kick (Punch)"),      QStringLiteral("drums/kick_hard01.ogg") },
					{ DrumRole::Snare,     QStringLiteral("Snare (Tight)"),     QStringLiteral("drums/snare04.ogg") },
					{ DrumRole::ClosedHat, QStringLiteral("Closed Hat"),        QStringLiteral("drums/hihat_closed01.ogg") },
					{ DrumRole::OpenHat,   QStringLiteral("Open Hat"),          QStringLiteral("drums/hihat_opened02.ogg") },
					{ DrumRole::Perc,      QStringLiteral("Shaker / Rim"),      QStringLiteral("drums/shaker01.ogg") }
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
		case GmDrumKey::GhostSnare:
			return DrumRole::Snare;
		case GmDrumKey::ClosedHat:
		case GmDrumKey::PedalHat:
		case GmDrumKey::Ride:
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
