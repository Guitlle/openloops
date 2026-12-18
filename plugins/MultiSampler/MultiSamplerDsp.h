/*
 * MultiSamplerDsp.h - RT-safe SFZ Multisampler & Acoustic E-Drum DSP Engine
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

#ifndef OPENLOOPS_MULTISAMPLER_DSP_H
#define OPENLOOPS_MULTISAMPLER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include "LmmsCommonMacros.h"
#include "SampleFrame.h"

namespace lmms
{

enum class DrumPiece : int
{
	Kick = 0,
	Snare = 1,
	Rim = 2,
	HiHat = 3,
	HiTom = 4,
	MidTom = 5,
	FloorTom = 6,
	CrashL = 7,
	CrashR = 8,
	Ride = 9,
	Perc = 10,
	Count = 11
};

enum class VelocityCurve : int
{
	Soft = 0,
	Natural = 1,
	Punchy = 2,
	Heavy = 3
};

enum class DrumMidiMap : int
{
	GmRoland = 0,
	Alesis = 1,
	YamahaDtx = 2,
	Custom = 3
};

enum class SfzLoopMode : uint8_t
{
	NoLoop = 0,
	OneShot = 1,
	LoopContinuous = 2,
	LoopSustain = 3
};

enum class SfzTriggerMode : uint8_t
{
	Attack = 0,
	Release = 1
};

struct MultiSamplerSample
{
	std::vector<int16_t> pcm; // Interleaved stereo (L, R, L, R, ...)
	int numFrames = 0;
	double sampleRate = 44100.0;
	int embeddedLoopStart = -1;
	int embeddedLoopEnd = -1;
	std::string name;
};

struct MultiSamplerCcGate
{
	int16_t cc = -1;
	uint8_t lo = 0;
	uint8_t hi = 127;
};

struct MultiSamplerRegion
{
	int sampleIndex = -1;
	int lokey = 0;
	int hikey = 127;
	int pitchKeycenter = 60;
	int lovel = 0;
	int hivel = 127;

	int seqLength = 1;
	int seqPosition = 1;
	float lorand = 0.0f;
	float hirand = 1.0f;

	int group = 0;
	int offBy = 0;
	bool offModeFast = true;
	int notePolyphony = 0;

	SfzTriggerMode trigger = SfzTriggerMode::Attack;
	SfzLoopMode loopMode = SfzLoopMode::NoLoop;

	int offset = 0;
	int loopStart = -1;
	int loopEnd = -1;
	int sampleEnd = -1;

	float volumeDb = 0.0f;
	float pan = 0.0f;           // -100 .. +100
	float tuneCents = 0.0f;
	float transposeSemis = 0.0f;
	float pitchKeytrack = 100.0f;
	float ampVeltrack = 100.0f;

	float ampegAttack = 0.001f; // seconds
	float ampegHold = 0.0f;
	float ampegDecay = 0.0f;
	float ampegSustain = 100.0f; // percent 0..100
	float ampegRelease = 0.25f;

	float cutoffHz = 20000.0f;
	float resonance = 0.0f;     // 0..1
	int swLast = -1;            // -1 = always active
	std::array<MultiSamplerCcGate, 4> ccGates{};
	uint8_t drumPiece = static_cast<uint8_t>(DrumPiece::Perc);
};

struct MultiSamplerPatch
{
	std::vector<std::shared_ptr<const MultiSamplerSample>> samples;
	std::vector<MultiSamplerRegion> regions;
	std::array<uint32_t, 129> keyRegionOffsets{};
	std::vector<int> keyRegionIndices;
	std::array<uint8_t, 128> defaultCc{};
	int swLokey = -1;
	int swHikey = -1;
	int swDefault = -1;
	bool isDrumKit = false;
	bool hasExplicitCc4 = false;
	std::string name;

	int findKeyForPiece(DrumPiece piece, int preferredKey) const noexcept
	{
		const uint8_t target = static_cast<uint8_t>(piece);
		// 1. Prefer the standard GM key if this patch actually maps that piece there
		if (preferredKey >= 0 && preferredKey < 128)
		{
			for (const auto& r : regions)
			{
				if (r.trigger == SfzTriggerMode::Attack
					&& r.drumPiece == target
					&& preferredKey >= r.lokey && preferredKey <= r.hikey)
				{
					return preferredKey;
				}
			}
		}
		// 2. Otherwise pick the best matching attack region classified as this drum piece
		int fallbackKey = -1;
		for (const auto& r : regions)
		{
			if (r.trigger != SfzTriggerMode::Attack || r.drumPiece != target) { continue; }
			const int k = std::clamp(r.pitchKeycenter, r.lokey, r.hikey);
			if (r.sampleIndex >= 0 && r.sampleIndex < static_cast<int>(samples.size()) && samples[static_cast<size_t>(r.sampleIndex)])
			{
				const auto& nm = samples[static_cast<size_t>(r.sampleIndex)]->name;
				// Avoid choosing a choke/edge articulation as primary audition hit if a center hit exists
				const bool isSecondary = (nm.find("Choke") != std::string::npos || nm.find("choke") != std::string::npos
					|| nm.find("Edge") != std::string::npos || nm.find("edge") != std::string::npos);
				if (!isSecondary) { return k; }
			}
			if (fallbackKey < 0) { fallbackKey = k; }
		}
		return fallbackKey;
	}

	void buildKeyIndex()
	{
		keyRegionIndices.clear();
		std::array<uint32_t, 128> counts{};
		for (const auto& r : regions)
		{
			const int lo = std::clamp(r.lokey, 0, 127);
			const int hi = std::clamp(r.hikey, lo, 127);
			for (int k = lo; k <= hi; ++k)
			{
				++counts[static_cast<size_t>(k)];
			}
		}
		uint32_t total = 0;
		for (int k = 0; k < 128; ++k)
		{
			keyRegionOffsets[static_cast<size_t>(k)] = total;
			total += counts[static_cast<size_t>(k)];
		}
		keyRegionOffsets[128] = total;
		keyRegionIndices.resize(total);

		std::array<uint32_t, 128> cursor{};
		for (int k = 0; k < 128; ++k)
		{
			cursor[static_cast<size_t>(k)] = keyRegionOffsets[static_cast<size_t>(k)];
		}
		const int nReg = static_cast<int>(regions.size());
		for (int idx = 0; idx < nReg; ++idx)
		{
			const auto& r = regions[static_cast<size_t>(idx)];
			const int lo = std::clamp(r.lokey, 0, 127);
			const int hi = std::clamp(r.hikey, lo, 127);
			for (int k = lo; k <= hi; ++k)
			{
				keyRegionIndices[cursor[static_cast<size_t>(k)]++] = idx;
			}
		}
	}
};

inline constexpr DrumPiece classifyDrumPiece(int midiKey) noexcept
{
	switch (midiKey)
	{
	case 35:
	case 36:
		return DrumPiece::Kick;
	case 38:
	case 40:
		return DrumPiece::Snare;
	case 37:
		return DrumPiece::Rim;
	case 22:
	case 26:
	case 42:
	case 44:
	case 46:
		return DrumPiece::HiHat;
	case 48:
	case 50:
		return DrumPiece::HiTom;
	case 45:
	case 47:
		return DrumPiece::MidTom;
	case 41:
	case 43:
		return DrumPiece::FloorTom;
	case 49:
	case 55:
		return DrumPiece::CrashL;
	case 52:
	case 57:
		return DrumPiece::CrashR;
	case 51:
	case 53:
	case 59:
		return DrumPiece::Ride;
	default:
		return DrumPiece::Perc;
	}
}

inline constexpr int drumPieceDefaultKey(DrumPiece piece) noexcept
{
	switch (piece)
	{
	case DrumPiece::Kick: return 36;
	case DrumPiece::Snare: return 38;
	case DrumPiece::Rim: return 37;
	case DrumPiece::HiHat: return 42;
	case DrumPiece::HiTom: return 48;
	case DrumPiece::MidTom: return 45;
	case DrumPiece::FloorTom: return 41;
	case DrumPiece::CrashL: return 49;
	case DrumPiece::CrashR: return 57;
	case DrumPiece::Ride: return 51;
	case DrumPiece::Perc: return 39;
	default: return 36;
	}
}

inline constexpr const char* drumPieceName(DrumPiece piece) noexcept
{
	switch (piece)
	{
	case DrumPiece::Kick: return "Kick";
	case DrumPiece::Snare: return "Snare";
	case DrumPiece::Rim: return "Rim / Stick";
	case DrumPiece::HiHat: return "Hi-Hat";
	case DrumPiece::HiTom: return "Hi Tom";
	case DrumPiece::MidTom: return "Mid Tom";
	case DrumPiece::FloorTom: return "Floor Tom";
	case DrumPiece::CrashL: return "Crash L";
	case DrumPiece::CrashR: return "Crash R";
	case DrumPiece::Ride: return "Ride";
	case DrumPiece::Perc: return "Perc";
	default: return "Perc";
	}
}

inline std::array<int8_t, 128> buildDrumMidiMap(DrumMidiMap preset) noexcept
{
	std::array<int8_t, 128> m{};
	for (int k = 0; k < 128; ++k)
	{
		m[static_cast<size_t>(k)] = static_cast<int8_t>(k);
	}

	switch (preset)
	{
	case DrumMidiMap::GmRoland:
		// Normalize common V-Drums bow/edge alternate notes to standard GM kit pieces
		m[22] = 42; // Closed Hat edge
		m[26] = 46; // Open Hat edge
		m[55] = 49; // Splash / Crash L alt
		m[52] = 57; // China / Crash R alt
		break;
	case DrumMidiMap::Alesis:
		// Alesis Nitro / Surge / Crimson common defaults
		m[21] = 44; // HH splash -> Pedal HH
		m[22] = 42;
		m[23] = 44;
		m[26] = 46;
		m[55] = 49;
		m[52] = 57;
		break;
	case DrumMidiMap::YamahaDtx:
		// Yamaha DTXplorer / DTXpress / DTX-PRO common mappings
		m[31] = 38; // Snare rim 1 -> Snare
		m[33] = 36; // Kick alt
		m[34] = 40; // Snare rimshot
		m[78] = 42; // Closed HH alt
		m[79] = 46; // Open HH alt
		break;
	case DrumMidiMap::Custom:
	default:
		break;
	}
	return m;
}

class MultiSamplerDsp
{
public:
	static constexpr int kMaxVoices = 96;
	static constexpr int kNumPieces = static_cast<int>(DrumPiece::Count);
	static constexpr int kRoomBufSize = 8192;
	static constexpr int kRoomBufMask = kRoomBufSize - 1;

	struct PieceMix
	{
		float levelDb = 0.0f;    // -24 .. +12 dB
		float pan = 0.0f;        // -100 .. +100 %
		float tuneSemis = 0.0f;  // -12 .. +12 st
		bool mute = false;
	};

	struct Params
	{
		const MultiSamplerPatch* patch = nullptr;
		VelocityCurve velCurve = VelocityCurve::Natural;
		float humanize = 0.15f;        // 0 .. 1
		float punch = 0.20f;           // 0 .. 1
		float room = 0.15f;            // 0 .. 1
		float width = 1.0f;            // 0 .. 2
		float outputGainDb = 0.0f;     // -24 .. +12 dB
		float attackScale = 1.0f;      // 0.1 .. 5.0
		float releaseScale = 1.0f;     // 0.1 .. 5.0
		float filterCutoffHz = 20000.0f; // 80 .. 20000 Hz
		float filterReso = 0.0f;       // 0 .. 0.85
		float pitchBendSemis = 0.0f;   // -24 .. +24 st
		std::array<PieceMix, kNumPieces> pieceMix{};
		std::array<int8_t, 128> midiMap = buildDrumMidiMap(DrumMidiMap::GmRoland);
	};

	MultiSamplerDsp() noexcept { reset(); }

	void reset() noexcept
	{
		for (auto& v : m_voices)
		{
			v.active = false;
		}
		for (auto& hn : m_heldNotes)
		{
			hn.held = false;
		}
		m_cc.fill(0);
		m_cc[7] = 127;
		m_cc[10] = 64;
		m_receivedCc4 = false;
		m_hatPedalClosed = false;
		m_samplesSinceNote44 = 100000u;
		m_rrCounters.fill(0u);
		m_activeKeyswitch = -1;
		m_lastPatch = nullptr;
		m_rngState = 0x5A17D39Bu;
		m_nextOrder = 1u;

		m_cachedSr = 0.0;
		m_roomTailSamplesLeft = 0;
		m_punchEnvFast = 0.0f;
		m_punchEnvSlow = 0.0f;
		m_roomBufL.fill(0.0f);
		m_roomBufR.fill(0.0f);
		m_roomWriteIdx = 0;
		m_roomLpL = 0.0f;
		m_roomLpR = 0.0f;
		m_smoothGain = 1.0f;
		m_smoothWidth = 1.0f;

		for (int i = 0; i < kNumPieces; ++i)
		{
			m_pieceActivity[i].store(0.0f, std::memory_order_relaxed);
		}
		for (int i = 0; i < 128; ++i)
		{
			m_keyActivity[i].store(0.0f, std::memory_order_relaxed);
		}
		m_activeVoicesAtomic.store(0, std::memory_order_relaxed);
		m_lastMidiKey.store(-1, std::memory_order_relaxed);
		m_lastMidiVel.store(0, std::memory_order_relaxed);
		m_cc4Atomic.store(0, std::memory_order_relaxed);
		m_sustainAtomic.store(false, std::memory_order_relaxed);
		m_chokeFlashAtomic.store(false, std::memory_order_relaxed);
	}

	void setPatchDefaults(const MultiSamplerPatch* patch) noexcept LMMS_NONBLOCKING
	{
		if (patch == m_lastPatch) { return; }
		const bool hadHardwareCc4 = m_receivedCc4;
		const uint8_t prevCc4 = m_cc[4];
		const bool prevHatClosed = m_hatPedalClosed;

		m_lastPatch = patch;
		for (auto& v : m_voices)
		{
			v.active = false;
		}
		for (auto& hn : m_heldNotes)
		{
			hn.held = false;
		}
		m_cc.fill(0);
		m_cc[7] = 127;
		m_cc[10] = 64;
		m_receivedCc4 = false;
		m_hatPedalClosed = false;
		m_samplesSinceNote44 = 100000u;
		m_rrCounters.fill(0u);
		if (patch)
		{
			m_cc = patch->defaultCc;
			m_activeKeyswitch = patch->swDefault;
			if (hadHardwareCc4 && patch->defaultCc[4] == 0)
			{
				m_cc[4] = prevCc4;
				m_receivedCc4 = true;
				m_hatPedalClosed = prevHatClosed;
			}
		}
		else
		{
			m_activeKeyswitch = -1;
		}
		m_cc4Atomic.store(m_cc[4], std::memory_order_relaxed);
		m_sustainAtomic.store(m_cc[64] >= 64, std::memory_order_relaxed);
	}

	void noteOn(uint32_t tag, int rawMidiKey, int velocity127, float notePan, const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (!p.patch || p.patch->regions.empty()) { return; }
		setPatchDefaults(p.patch);

		const int rawKey = std::clamp(rawMidiKey, 0, 127);
		const int mappedKey = std::clamp(
			p.patch->isDrumKit ? static_cast<int>(p.midiMap[static_cast<size_t>(rawKey)]) : rawKey,
			0, 127);

		// Handle SFZ keyswitches cleanly without spawning silent audio voices
		if (p.patch->swLokey >= 0 && rawKey >= p.patch->swLokey && rawKey <= p.patch->swHikey)
		{
			m_activeKeyswitch = rawKey;
			m_lastMidiKey.store(rawKey, std::memory_order_relaxed);
			m_lastMidiVel.store(std::clamp(velocity127, 0, 127), std::memory_order_relaxed);
			return;
		}

		const int curvedVel = applyVelocityCurve(std::clamp(velocity127, 1, 127), p.velCurve);

		// Intelligent e-drum Hi-Hat CC4 pedal adaptation when loaded SFZ kit has no explicit CC4 logic
		int effectiveKey = mappedKey;
		float hatCloseScale = 1.0f;
		if (p.patch->isDrumKit && !p.patch->hasExplicitCc4 && m_receivedCc4)
		{
			const int cc4 = m_cc[4];
			if (mappedKey == 46) // Open Hat
			{
				if (cc4 >= 90)
				{
					effectiveKey = 42; // Switch to Closed Hat
				}
				else if (cc4 >= 40)
				{
					// Smoothly tighten open hat decay as foot closes pedal (40..89)
					const float t = static_cast<float>(cc4 - 40) / 50.0f;
					hatCloseScale = 1.0f - t * 0.78f;
				}
			}
		}

		if (effectiveKey == 44)
		{
			m_samplesSinceNote44 = 0u;
		}

		m_lastMidiKey.store(rawKey, std::memory_order_relaxed);
		m_lastMidiVel.store(curvedVel, std::memory_order_relaxed);

		m_heldNotes[static_cast<size_t>(rawKey)] = HeldNote{
			true, rawKey, effectiveKey, curvedVel, notePan, m_nextOrder++
		};

		triggerRegionsForKey(
			tag, rawKey, effectiveKey, curvedVel, notePan, SfzTriggerMode::Attack, hatCloseScale, p);
	}

	void noteOff(uint32_t tag, const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (!p.patch) { return; }

		const bool sustainDown = (m_cc[64] >= 64);
		int releasedRawKey = -1;
		int releasedMappedKey = -1;
		int releasedVel = 64;
		float releasedPan = 0.0f;

		for (auto& v : m_voices)
		{
			if (!v.active || v.tag != tag) { continue; }
			if (v.loopMode == SfzLoopMode::OneShot) { continue; }

			releasedRawKey = v.rawKey;
			releasedMappedKey = v.mappedKey;
			releasedVel = v.vel127;
			releasedPan = v.notePan;

			if (sustainDown && !p.patch->isDrumKit)
			{
				v.sustainHeld = true;
			}
			else if (v.envStage != EnvStage::Release && v.envStage != EnvStage::ChokeFade)
			{
				v.envStage = EnvStage::Release;
				v.envSamplesInStage = 0.0f;
				v.releaseStartLevel = v.envLevel;
			}
		}

		if (releasedRawKey >= 0 && releasedRawKey < 128)
		{
			m_heldNotes[static_cast<size_t>(releasedRawKey)].held = false;
			if (!sustainDown)
			{
				triggerReleaseSamples(releasedRawKey, releasedMappedKey, releasedVel, releasedPan, p);
			}
		}
	}

	void setCc(int ccNum, int value, const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (p.patch) { setPatchDefaults(p.patch); }
		const int cc = std::clamp(ccNum, 0, 127);
		const int val = std::clamp(value, 0, 127);
		m_cc[static_cast<size_t>(cc)] = static_cast<uint8_t>(val);

		if (cc == 4)
		{
			m_receivedCc4 = true;
			m_cc4Atomic.store(val, std::memory_order_relaxed);
			if (p.patch && p.patch->isDrumKit && !p.patch->hasExplicitCc4)
			{
				// Hysteresis latch handles both smooth continuous e-drum pedals (60->75->88->95)
				// and discrete switch pedals cleanly without missing transitions.
				if (!m_hatPedalClosed && val >= 92)
				{
					m_hatPedalClosed = true;
					// Choke ringing open/semi-open hat voices smoothly
					for (auto& v : m_voices)
					{
						if (v.active && (v.mappedKey == 46 || v.mappedKey == 26))
						{
							startFastChoke(v, 0.010f);
						}
					}
					const double srRef = (m_cachedSr > 8000.0) ? m_cachedSr : 44100.0;
					const uint32_t dedupSamples = static_cast<uint32_t>(srRef * 0.060);
					if (m_samplesSinceNote44 >= dedupSamples)
					{
						m_samplesSinceNote44 = 0u;
						const int chickVel = std::clamp(62 + (val - 90) * 2, 45, 115);
						triggerRegionsForKey(
							0u, 44, 44, chickVel, 0.0f, SfzTriggerMode::Attack, 1.0f, p);
					}
				}
				else if (m_hatPedalClosed && val <= 64)
				{
					m_hatPedalClosed = false;
				}
			}
		}
		else if (cc == 64)
		{
			const bool nowDown = (val >= 64);
			m_sustainAtomic.store(nowDown, std::memory_order_relaxed);
			if (!nowDown && p.patch)
			{
				struct RelItem { bool pending = false; int rawKey = 0; int mappedKey = 0; int vel = 64; float pan = 0.0f; };
				std::array<RelItem, 128> relItems{};
				for (auto& v : m_voices)
				{
					if (v.active && v.sustainHeld)
					{
						v.sustainHeld = false;
						if (v.loopMode != SfzLoopMode::OneShot
							&& v.envStage != EnvStage::Release && v.envStage != EnvStage::ChokeFade)
						{
							v.envStage = EnvStage::Release;
							v.envSamplesInStage = 0.0f;
							v.releaseStartLevel = v.envLevel;
						}
						if (v.rawKey >= 0 && v.rawKey < 128)
						{
							relItems[static_cast<size_t>(v.rawKey)] = RelItem{true, v.rawKey, v.mappedKey, v.vel127, v.notePan};
						}
					}
				}
				for (const auto& ri : relItems)
				{
					if (ri.pending)
					{
						triggerReleaseSamples(ri.rawKey, ri.mappedKey, ri.vel, ri.pan, p);
					}
				}
			}
		}
		else if (cc == 120) // MIDI All Sound Off (Panic) — choke ALL voices including ringing cymbals
		{
			m_cc[64] = 0;
			m_sustainAtomic.store(false, std::memory_order_relaxed);
			for (auto& v : m_voices)
			{
				if (v.active) { startFastChoke(v, 0.006f); }
			}
		}
		else if (cc == 123) // MIDI All Notes Off — release sustained/held voices
		{
			m_cc[64] = 0;
			m_sustainAtomic.store(false, std::memory_order_relaxed);
			for (auto& v : m_voices)
			{
				if (!v.active) { continue; }
				v.sustainHeld = false;
				if (v.loopMode != SfzLoopMode::OneShot
					&& v.envStage != EnvStage::Release && v.envStage != EnvStage::ChokeFade)
				{
					v.envStage = EnvStage::Release;
					v.envSamplesInStage = 0.0f;
					v.releaseStartLevel = v.envLevel;
				}
			}
		}
	}

	void polyAftertouch(int rawMidiKey, int pressure, const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (pressure <= 0 || !p.patch) { return; }
		const int rawKey = std::clamp(rawMidiKey, 0, 127);
		const int mappedKey = std::clamp(
			p.patch->isDrumKit ? static_cast<int>(p.midiMap[static_cast<size_t>(rawKey)]) : rawKey,
			0, 127);

		// Multi-zone e-drum cymbals (Roland/Alesis/Yamaha) often send PolyAT on the edge note
		// while the bow or bell note is ringing -> choke all voices belonging to that cymbal piece.
		const DrumPiece targetPiece = classifyDrumPiece(mappedKey);
		const bool chokeWholeCymbal = p.patch->isDrumKit && (
			targetPiece == DrumPiece::CrashL
			|| targetPiece == DrumPiece::CrashR
			|| targetPiece == DrumPiece::Ride
			|| targetPiece == DrumPiece::HiHat);

		bool chokedAny = false;
		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }
			if (v.rawKey == rawKey || v.mappedKey == mappedKey
				|| (chokeWholeCymbal && v.drumPiece == static_cast<uint8_t>(targetPiece)))
			{
				startFastChoke(v, 0.045f); // Realistic hand cymbal grab (~45 ms damp)
				chokedAny = true;
			}
		}
		if (chokedAny)
		{
			m_chokeFlashAtomic.store(true, std::memory_order_relaxed);
		}
	}

	void render(SampleFrame* out, int frames, double sampleRate, const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (!out || frames <= 0) { return; }

		const double sr = (sampleRate > 8000.0) ? sampleRate : 44100.0;
		const float srf = static_cast<float>(sr);
		ensureSampleRateCoeffs(sr);

		if (m_samplesSinceNote44 < 0x7FFFFFFFu)
		{
			m_samplesSinceNote44 += static_cast<uint32_t>(frames);
		}

		for (int i = 0; i < frames; ++i)
		{
			out[i] = SampleFrame{0.0f, 0.0f};
		}

		setPatchDefaults(p.patch);

		const float blockDecay = std::exp(-static_cast<float>(frames) / (0.14f * srf));
		std::array<float, kNumPieces> piecePeak{};
		std::array<float, 128> keyPeak{};

		const MultiSamplerPatch* patch = p.patch;
		if (!patch || patch->samples.empty() || patch->regions.empty())
		{
			m_activeVoicesAtomic.store(0, std::memory_order_relaxed);
			decayTelemetry(blockDecay, piecePeak, keyPeak);
			return;
		}

		const float atkScale = std::clamp(p.attackScale, 0.1f, 5.0f);
		const float relScale = std::clamp(p.releaseScale, 0.1f, 5.0f);
		const float globalCutHz = std::clamp(p.filterCutoffHz, 80.0f, srf * 0.45f);
		const float globalRes = std::clamp(p.filterReso, 0.0f, 0.85f);
		const float pitchBend = std::clamp(p.pitchBendSemis, -24.0f, 24.0f);
		const float targetOutGain = std::pow(10.0f, std::clamp(p.outputGainDb, -24.0f, 12.0f) / 20.0f);
		const float targetWidth = std::clamp(p.width, 0.0f, 2.0f);

		int activeCount = 0;

		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }
			if (v.regionIndex < 0 || v.regionIndex >= static_cast<int>(patch->regions.size()))
			{
				v.active = false;
				continue;
			}
			const auto& reg = patch->regions[static_cast<size_t>(v.regionIndex)];
			if (reg.sampleIndex < 0 || reg.sampleIndex >= static_cast<int>(patch->samples.size()))
			{
				v.active = false;
				continue;
			}
			const auto* sampPtr = patch->samples[static_cast<size_t>(reg.sampleIndex)].get();
			if (!sampPtr || sampPtr->numFrames <= 0
				|| sampPtr->pcm.size() < static_cast<size_t>(sampPtr->numFrames * 2))
			{
				v.active = false;
				continue;
			}
			const auto& samp = *sampPtr;

			const auto& pm = p.pieceMix[static_cast<size_t>(std::min<int>(v.drumPiece, kNumPieces - 1))];
			if (patch->isDrumKit && pm.mute)
			{
				// Smooth 12 ms choke fade when muted live (zero click/pop)
				startFastChoke(v, 0.012f);
			}

			// Compute sample playback rate increment
			const double srRatio = samp.sampleRate / sr;
			const float pieceTune = patch->isDrumKit ? pm.tuneSemis : 0.0f;
			const float pitchOffsetSemis =
				(static_cast<float>(v.mappedKey - reg.pitchKeycenter) * (reg.pitchKeytrack * 0.01f))
				+ reg.transposeSemis
				+ pieceTune
				+ (reg.tuneCents * 0.01f)
				+ v.humanizePitchCents * 0.01f
				+ (patch->isDrumKit ? 0.0f : pitchBend);
			const double rate = srRatio * std::exp2(static_cast<double>(pitchOffsetSemis) / 12.0);

			// Effective gain & constant-power stereo panning
			const float pieceGain = patch->isDrumKit
				? std::pow(10.0f, std::clamp(pm.levelDb, -24.0f, 12.0f) / 20.0f)
				: 1.0f;
			const float totalGain = v.baseGain * pieceGain;

			const float totalPan = std::clamp(
				(reg.pan * 0.01f) + v.notePan + (patch->isDrumKit ? pm.pan * 0.01f : 0.0f),
				-1.0f, 1.0f);
			const float panAngle = (totalPan + 1.0f) * 0.25f * std::numbers::pi_v<float>;
			const float panL = std::cos(panAngle) * std::numbers::sqrt2_v<float>;
			const float panR = std::sin(panAngle) * std::numbers::sqrt2_v<float>;

			// Loop bounds resolution (maxEnd is exclusive frame count, matching libsndfile loopEnd).
			// Never synthesize a 0..maxEnd loop when loop points are absent — re-looping from frame 0
			// would repeatedly re-trigger attack transients on instruments like electric pianos.
			const int maxEnd = (reg.sampleEnd > 0 && reg.sampleEnd <= samp.numFrames)
				? reg.sampleEnd
				: samp.numFrames;
			const int lastValidIdx = std::max(0, maxEnd - 1);
			const int loopS = (reg.loopStart >= 0) ? reg.loopStart : samp.embeddedLoopStart;
			const int loopE = (reg.loopEnd > 0) ? reg.loopEnd : samp.embeddedLoopEnd;
			const bool wantsLoop = (reg.loopMode == SfzLoopMode::LoopContinuous)
				|| (reg.loopMode == SfzLoopMode::LoopSustain && v.envStage != EnvStage::Release);
			const bool hasValidLoop = wantsLoop && loopS >= 0 && loopE > loopS + 8 && loopE <= maxEnd;

			// Per-voice ZDF lowpass filter setup
			const float voiceCutHz = std::min(globalCutHz, reg.cutoffHz);
			const float voiceRes = std::clamp(std::max(globalRes, reg.resonance) + v.humanizeRes, 0.0f, 0.88f);
			const bool useFilter = (voiceCutHz < srf * 0.42f && voiceCutHz < 19200.0f) || (voiceRes > 0.02f);
			float svfG = 0.0f;
			float svfK = 2.0f;
			float svfA1 = 0.0f, svfA2 = 0.0f, svfA3 = 0.0f;
			if (useFilter)
			{
				svfG = std::tan(std::numbers::pi_v<float> * std::clamp(voiceCutHz, 40.0f, srf * 0.44f) / srf);
				svfK = 2.0f - 1.85f * voiceRes;
				svfA1 = 1.0f / (1.0f + svfG * (svfG + svfK));
				svfA2 = svfG * svfA1;
				svfA3 = svfG * svfA2;
			}

			// AHDSR stage durations in samples (precompute exponential decay multiplier once per block)
			const float atkSamples = std::max(1.0f, reg.ampegAttack * (patch->isDrumKit ? 1.0f : atkScale) * srf);
			const float holdSec = (v.holdOverrideSec >= 0.0f) ? v.holdOverrideSec : reg.ampegHold;
			const float holdSamples = std::max(0.0f, holdSec * srf);
			const float decSamples = std::max(1.0f, reg.ampegDecay * srf);
			const float decayCoeff = (reg.ampegDecay > 0.0005f) ? std::exp(-4.5f / decSamples) : 0.0f;
			const float sustainLevel = std::clamp(reg.ampegSustain * 0.01f, 0.0f, 1.0f);
			const float relSec = (v.envStage == EnvStage::ChokeFade)
				? v.chokeTimeSec
				: std::max(0.004f, v.releaseTimeSec * (v.loopMode == SfzLoopMode::OneShot ? 1.0f : relScale));
			const float relSamples = std::max(4.0f, relSec * srf);
			const float invRelSamples = 1.0f / relSamples;

			constexpr float kInv32768 = 1.0f / 32768.0f;
			const int16_t* pcm = samp.pcm.data();
			bool stillAlive = true;
			const double loopLenD = hasValidLoop ? static_cast<double>(loopE - loopS) : 0.0;
			const double loopEndD = static_cast<double>(loopE);
			const double maxEndD = static_cast<double>(lastValidIdx);

			for (int i = 0; i < frames; ++i)
			{
				// Envelope update (branch-minimal, zero transcendentals per sample)
				switch (v.envStage)
				{
				case EnvStage::Attack:
					v.envLevel = std::min(1.0f, v.envSamplesInStage / atkSamples);
					v.envSamplesInStage += 1.0f;
					if (v.envSamplesInStage >= atkSamples)
					{
						v.envLevel = 1.0f;
						v.envSamplesInStage = 0.0f;
						v.envStage = (holdSamples > 1.0f) ? EnvStage::Hold
							: (v.autoReleaseAfterHold ? EnvStage::Release
							: ((reg.ampegDecay > 0.0005f) ? EnvStage::Decay : EnvStage::Sustain));
						if (v.envStage == EnvStage::Release) { v.releaseStartLevel = 1.0f; }
					}
					break;
				case EnvStage::Hold:
					v.envLevel = 1.0f;
					v.envSamplesInStage += 1.0f;
					if (v.envSamplesInStage >= holdSamples)
					{
						v.envSamplesInStage = 0.0f;
						if (v.autoReleaseAfterHold)
						{
							v.releaseStartLevel = 1.0f;
							v.envStage = EnvStage::Release;
						}
						else
						{
							v.envStage = (reg.ampegDecay > 0.0005f) ? EnvStage::Decay : EnvStage::Sustain;
						}
					}
					break;
				case EnvStage::Decay:
					v.envLevel = sustainLevel + (v.envLevel - sustainLevel) * decayCoeff;
					v.envSamplesInStage += 1.0f;
					if (v.envSamplesInStage >= decSamples)
					{
						v.envLevel = sustainLevel;
						v.envStage = EnvStage::Sustain;
					}
					break;
				case EnvStage::Sustain:
					v.envLevel = sustainLevel;
					break;
				case EnvStage::Release:
				case EnvStage::ChokeFade:
				{
					const float t = v.envSamplesInStage * invRelSamples;
					if (t >= 1.0f)
					{
						v.envLevel = 0.0f;
						stillAlive = false;
					}
					else
					{
						v.envLevel = v.releaseStartLevel * (1.0f - t) * (1.0f - 0.35f * t);
					}
					v.envSamplesInStage += 1.0f;
					break;
				}
				}

				if (!stillAlive) { break; }

				// Sample lookup + 4-point Hermite cubic interpolation (crisp cymbals & pitched pianos)
				if (hasValidLoop)
				{
					while (v.playPos >= loopEndD)
					{
						v.playPos -= loopLenD;
					}
				}
				else if (v.playPos >= maxEndD)
				{
					stillAlive = false;
					break;
				}

				const int idx0 = std::clamp(static_cast<int>(v.playPos), 0, lastValidIdx);
				const float frac = static_cast<float>(v.playPos - static_cast<double>(idx0));

				int idxM1 = idx0 - 1;
				int idx1 = idx0 + 1;
				int idx2 = idx0 + 2;
				if (hasValidLoop)
				{
					if (idxM1 < loopS) { idxM1 = (idx0 == loopS) ? (loopE - 1) : std::max(0, idxM1); }
					if (idx1 >= loopE) { idx1 -= (loopE - loopS); }
					if (idx2 >= loopE) { idx2 -= (loopE - loopS); }
				}
				else
				{
					if (idxM1 < 0) { idxM1 = 0; }
					if (idx1 > lastValidIdx) { idx1 = lastValidIdx; }
					if (idx2 > lastValidIdx) { idx2 = lastValidIdx; }
				}

				float sL = hermite4(
					static_cast<float>(pcm[idxM1 * 2]),
					static_cast<float>(pcm[idx0 * 2]),
					static_cast<float>(pcm[idx1 * 2]),
					static_cast<float>(pcm[idx2 * 2]),
					frac) * kInv32768;
				float sR = hermite4(
					static_cast<float>(pcm[idxM1 * 2 + 1]),
					static_cast<float>(pcm[idx0 * 2 + 1]),
					static_cast<float>(pcm[idx1 * 2 + 1]),
					static_cast<float>(pcm[idx2 * 2 + 1]),
					frac) * kInv32768;

				if (useFilter)
				{
					auto runSvf = [&](float x, float& ic1, float& ic2) noexcept -> float {
						const float v3 = x - ic2;
						const float v1 = svfA1 * ic1 + svfA2 * v3;
						const float v2 = ic2 + svfA2 * ic1 + svfA3 * v3;
						ic1 = 2.0f * v1 - ic1;
						ic2 = 2.0f * v2 - ic2;
						return v2;
					};
					sL = runSvf(sL, v.ic1L, v.ic2L);
					sR = runSvf(sR, v.ic1R, v.ic2R);
				}

				const float envGain = v.envLevel * totalGain;
				const float outL = sL * envGain * panL;
				const float outR = sR * envGain * panR;

				out[i][0] += outL;
				out[i][1] += outR;

				const float mag = std::max(std::abs(outL), std::abs(outR));
				const size_t dp = static_cast<size_t>(std::min<int>(v.drumPiece, kNumPieces - 1));
				const size_t mk = static_cast<size_t>(std::clamp(v.mappedKey, 0, 127));
				piecePeak[dp] = std::max(piecePeak[dp], mag);
				keyPeak[mk] = std::max(keyPeak[mk], mag);

				v.playPos += rate;
			}

			v.active = stillAlive;
			if (stillAlive) { ++activeCount; }
		}

		// =====================================================================
		// Master Organic Acoustic Polish: Punch + Room Ambience + Width + Gain
		// =====================================================================
		const float punchAmt = std::clamp(p.punch, 0.0f, 1.0f);
		const float roomAmt = std::clamp(p.room, 0.0f, 1.0f);

		if (activeCount > 0)
		{
			m_roomTailSamplesLeft = (roomAmt > 1e-4f) ? static_cast<int>(0.45 * sr) : 0;
		}
		else if (m_roomTailSamplesLeft > 0)
		{
			m_roomTailSamplesLeft = std::max(0, m_roomTailSamplesLeft - frames);
		}

		if (activeCount == 0 && m_roomTailSamplesLeft <= 0)
		{
			// Zero-CPU idle bypass when silent and room tail has fully decayed
			m_smoothGain = targetOutGain;
			m_smoothWidth = targetWidth;
			m_punchEnvFast = 0.0f;
			m_punchEnvSlow = 0.0f;
			m_roomLpL = 0.0f;
			m_roomLpR = 0.0f;
			m_activeVoicesAtomic.store(0, std::memory_order_relaxed);
			decayTelemetry(blockDecay, piecePeak, keyPeak);
			return;
		}

		const bool doPunch = (punchAmt > 1e-4f);
		const bool doRoom = (roomAmt > 1e-4f);
		const float punchDrive = 1.0f + 0.18f * punchAmt;
		const float roomFb = 0.28f * roomAmt;
		const float roomWet = roomAmt * 0.42f;

		for (int i = 0; i < frames; ++i)
		{
			m_smoothGain += m_smoothAlpha * (targetOutGain - m_smoothGain);
			m_smoothWidth += m_smoothAlpha * (targetWidth - m_smoothWidth);

			float l = out[i][0];
			float r = out[i][1];

			// Transient Punch enhancer + gentle console glue (fast smooth Padé tanh)
			if (doPunch)
			{
				const float det = std::max(std::abs(l), std::abs(r));
				m_punchEnvFast += ((det > m_punchEnvFast) ? m_fastAtk : m_fastRel) * (det - m_punchEnvFast);
				m_punchEnvSlow += ((det > m_punchEnvSlow) ? m_slowAtk : m_slowRel) * (det - m_punchEnvSlow);
				const float diff = std::clamp((m_punchEnvFast - m_punchEnvSlow) * 6.0f, 0.0f, 1.0f);
				const float punchMul = (1.0f + punchAmt * 0.85f * diff) * punchDrive;
				l = fastTanh(l * punchMul);
				r = fastTanh(r * punchMul);
			}

			// Studio Room Ambience (4-tap early reflections + feedback tail, denormal-safe)
			if (doRoom)
			{
				m_roomBufL[m_roomWriteIdx] = l + m_roomLpR * roomFb;
				m_roomBufR[m_roomWriteIdx] = r + m_roomLpL * roomFb;
				const float rawL =
					0.34f * readRoomTap(m_roomBufL, m_erTapsL[0])
					- 0.27f * readRoomTap(m_roomBufR, m_erTapsL[1])
					+ 0.21f * readRoomTap(m_roomBufL, m_erTapsL[2])
					- 0.15f * readRoomTap(m_roomBufR, m_erTapsL[3]);
				const float rawR =
					0.34f * readRoomTap(m_roomBufR, m_erTapsR[0])
					- 0.27f * readRoomTap(m_roomBufL, m_erTapsR[1])
					+ 0.21f * readRoomTap(m_roomBufR, m_erTapsR[2])
					- 0.15f * readRoomTap(m_roomBufL, m_erTapsR[3]);
				m_roomLpL += m_roomDamp * (rawL - m_roomLpL);
				m_roomLpR += m_roomDamp * (rawR - m_roomLpR);
				if (std::abs(m_roomLpL) < 1e-20f) { m_roomLpL = 0.0f; }
				if (std::abs(m_roomLpR) < 1e-20f) { m_roomLpR = 0.0f; }

				l += m_roomLpL * roomWet;
				r += m_roomLpR * roomWet;
				m_roomWriteIdx = (m_roomWriteIdx + 1) & kRoomBufMask;
			}

			// M/S Width & Output Gain
			if (std::abs(m_smoothWidth - 1.0f) > 1e-3f)
			{
				const float mid = 0.5f * (l + r);
				const float side = 0.5f * (l - r) * m_smoothWidth;
				l = mid + side;
				r = mid - side;
			}

			out[i][0] = l * m_smoothGain;
			out[i][1] = r * m_smoothGain;
		}

		m_activeVoicesAtomic.store(activeCount, std::memory_order_relaxed);
		decayTelemetry(blockDecay, piecePeak, keyPeak);
	}

	// Lock-free telemetry accessors
	int activeVoiceCount() const noexcept { return m_activeVoicesAtomic.load(std::memory_order_relaxed); }
	float pieceActivity(int pieceIdx) const noexcept
	{
		return (pieceIdx >= 0 && pieceIdx < kNumPieces)
			? m_pieceActivity[static_cast<size_t>(pieceIdx)].load(std::memory_order_relaxed)
			: 0.0f;
	}
	float keyActivity(int midiKey) const noexcept
	{
		return (midiKey >= 0 && midiKey < 128)
			? m_keyActivity[static_cast<size_t>(midiKey)].load(std::memory_order_relaxed)
			: 0.0f;
	}
	int lastMidiKey() const noexcept { return m_lastMidiKey.load(std::memory_order_relaxed); }
	int lastMidiVel() const noexcept { return m_lastMidiVel.load(std::memory_order_relaxed); }
	int cc4Value() const noexcept { return m_cc4Atomic.load(std::memory_order_relaxed); }
	bool sustainActive() const noexcept { return m_sustainAtomic.load(std::memory_order_relaxed); }
	bool consumeChokeFlash() noexcept { return m_chokeFlashAtomic.exchange(false, std::memory_order_relaxed); }

private:
	enum class EnvStage : uint8_t
	{
		Attack = 0,
		Hold = 1,
		Decay = 2,
		Sustain = 3,
		Release = 4,
		ChokeFade = 5
	};

	struct Voice
	{
		bool active = false;
		bool sustainHeld = false;
		uint32_t tag = 0;
		uint32_t order = 0;
		int rawKey = 60;
		int mappedKey = 60;
		int vel127 = 100;
		int regionIndex = -1;
		int group = 0;
		int offBy = 0;
		bool offModeFast = true;
		uint8_t drumPiece = static_cast<uint8_t>(DrumPiece::Perc);
		SfzLoopMode loopMode = SfzLoopMode::NoLoop;

		double playPos = 0.0;
		float notePan = 0.0f;
		float baseGain = 1.0f;
		float humanizePitchCents = 0.0f;
		float humanizeRes = 0.0f;

		EnvStage envStage = EnvStage::Attack;
		float envLevel = 0.0f;
		float envSamplesInStage = 0.0f;
		float releaseStartLevel = 1.0f;
		float releaseTimeSec = 0.25f;
		float chokeTimeSec = 0.006f;
		float holdOverrideSec = -1.0f;
		bool autoReleaseAfterHold = false;

		float ic1L = 0.0f, ic2L = 0.0f;
		float ic1R = 0.0f, ic2R = 0.0f;
	};

	struct HeldNote
	{
		bool held = false;
		int rawKey = 60;
		int mappedKey = 60;
		int vel127 = 100;
		float notePan = 0.0f;
		uint32_t order = 0;
	};

	static int applyVelocityCurve(int vel, VelocityCurve curve) noexcept
	{
		const float norm = static_cast<float>(std::clamp(vel, 1, 127)) / 127.0f;
		float shaped = norm;
		switch (curve)
		{
		case VelocityCurve::Soft:
			shaped = std::pow(norm, 0.65f);
			break;
		case VelocityCurve::Natural:
			shaped = norm;
			break;
		case VelocityCurve::Punchy:
			shaped = std::clamp(0.75f * norm + 0.25f * std::pow(norm, 0.55f), 0.01f, 1.0f);
			break;
		case VelocityCurve::Heavy:
			shaped = std::pow(norm, 1.65f);
			break;
		}
		return std::clamp(static_cast<int>(std::lround(shaped * 127.0f)), 1, 127);
	}

	uint32_t nextRandU24() noexcept
	{
		uint32_t x = m_rngState;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		m_rngState = x;
		return x & 0xFFFFFFu;
	}

	float nextRandBipolar() noexcept
	{
		return (static_cast<float>(nextRandU24() & 0xFFFFu) / 32767.5f) - 1.0f;
	}

	static inline float fastTanh(float x) noexcept
	{
		const float xc = std::clamp(x, -3.0f, 3.0f);
		const float x2 = xc * xc;
		return xc * (27.0f + x2) / (27.0f + 9.0f * x2);
	}

	static inline float hermite4(float y0, float y1, float y2, float y3, float t) noexcept
	{
		const float c0 = y1;
		const float c1 = 0.5f * (y2 - y0);
		const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
		const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
		return ((c3 * t + c2) * t + c1) * t + c0;
	}

	void ensureSampleRateCoeffs(double sr) noexcept
	{
		if (sr == m_cachedSr) { return; }
		m_cachedSr = sr;
		const float srf = static_cast<float>(sr);
		m_smoothAlpha = 1.0f - std::exp(-1.0f / (0.012f * srf));
		m_fastAtk = 1.0f - std::exp(-1.0f / (0.0008f * srf));
		m_fastRel = 1.0f - std::exp(-1.0f / (0.012f * srf));
		m_slowAtk = 1.0f - std::exp(-1.0f / (0.025f * srf));
		m_slowRel = 1.0f - std::exp(-1.0f / (0.140f * srf));
		m_roomDamp = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 5200.0f / srf);
		m_erTapsL = {0.0061f * srf, 0.0137f * srf, 0.0229f * srf, 0.0341f * srf};
		m_erTapsR = {0.0079f * srf, 0.0163f * srf, 0.0263f * srf, 0.0389f * srf};
	}

	float readRoomTap(const std::array<float, kRoomBufSize>& ring, float delaySamples) const noexcept
	{
		const float clamped = std::clamp(delaySamples, 1.0f, static_cast<float>(kRoomBufSize - 2));
		const int dInt = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(dInt);
		const int idx0 = (m_roomWriteIdx - dInt) & kRoomBufMask;
		const int idx1 = (idx0 - 1) & kRoomBufMask;
		return ring[idx0] + frac * (ring[idx1] - ring[idx0]);
	}

	static void startFastChoke(Voice& v, float fadeSec) noexcept
	{
		if (v.envStage == EnvStage::ChokeFade && v.chokeTimeSec <= fadeSec) { return; }
		v.sustainHeld = false;
		v.envStage = EnvStage::ChokeFade;
		v.envSamplesInStage = 0.0f;
		v.releaseStartLevel = v.envLevel;
		v.chokeTimeSec = std::max(0.002f, fadeSec);
	}

	void enforceChokeAndPolyphony(const MultiSamplerRegion& reg, int mappedKey, uint32_t spawnBatchOrder) noexcept
	{
		// Choke group handling (ignore voices spawned in the same hit batch)
		if (reg.group > 0)
		{
			for (auto& v : m_voices)
			{
				if (!v.active || v.order >= spawnBatchOrder) { continue; }
				if (v.offBy == reg.group)
				{
					if (v.offModeFast)
					{
						startFastChoke(v, 0.006f);
					}
					else if (v.envStage != EnvStage::Release && v.envStage != EnvStage::ChokeFade)
					{
						v.sustainHeld = false;
						v.envStage = EnvStage::Release;
						v.envSamplesInStage = 0.0f;
						v.releaseStartLevel = v.envLevel;
					}
				}
			}
		}

		// Per-key polyphony cap
		if (reg.notePolyphony > 0)
		{
			int sameCount = 0;
			int oldestIdx = -1;
			uint32_t oldestOrder = UINT32_MAX;
			for (int i = 0; i < kMaxVoices; ++i)
			{
				const auto& v = m_voices[static_cast<size_t>(i)];
				if (!v.active || v.envStage == EnvStage::ChokeFade) { continue; }
				if (v.mappedKey == mappedKey && v.group == reg.group)
				{
					++sameCount;
					if (v.order < oldestOrder)
					{
						oldestOrder = v.order;
						oldestIdx = i;
					}
				}
			}
			if (sameCount >= reg.notePolyphony && oldestIdx >= 0)
			{
				startFastChoke(m_voices[static_cast<size_t>(oldestIdx)], 0.008f);
			}
		}
	}

	int allocateVoiceSlot() noexcept
	{
		int bestReleaseIdx = -1;
		float lowestRelLevel = 100.0f;
		int oldestIdx = 0;
		uint32_t oldestOrder = UINT32_MAX;

		for (int i = 0; i < kMaxVoices; ++i)
		{
			const auto& v = m_voices[static_cast<size_t>(i)];
			if (!v.active) { return i; }
			if (v.envStage == EnvStage::Release || v.envStage == EnvStage::ChokeFade)
			{
				if (v.envLevel < lowestRelLevel)
				{
					lowestRelLevel = v.envLevel;
					bestReleaseIdx = i;
				}
			}
			if (v.order < oldestOrder)
			{
				oldestOrder = v.order;
				oldestIdx = i;
			}
		}
		return (bestReleaseIdx >= 0) ? bestReleaseIdx : oldestIdx;
	}

	bool regionMatchesCcAndSw(const MultiSamplerRegion& r) const noexcept
	{
		if (r.swLast >= 0 && m_activeKeyswitch >= 0 && r.swLast != m_activeKeyswitch)
		{
			return false;
		}
		for (const auto& g : r.ccGates)
		{
			if (g.cc < 0 || g.cc >= 128) { break; }
			const uint8_t cur = m_cc[static_cast<size_t>(g.cc)];
			if (cur < g.lo || cur > g.hi) { return false; }
		}
		return true;
	}

	void triggerRegionsForKey(
		uint32_t tag,
		int rawKey,
		int mappedKey,
		int curvedVel,
		float notePan,
		SfzTriggerMode trig,
		float hatCloseScale,
		const Params& p) noexcept
	{
		const MultiSamplerPatch* patch = p.patch;
		if (!patch) { return; }

		// Advance round-robin counter once per strike so multi-mic regions stay synchronized
		const uint32_t rrStep = (trig == SfzTriggerMode::Attack)
			? (m_rrCounters[static_cast<size_t>(mappedKey)]++)
			: m_rrCounters[static_cast<size_t>(mappedKey)];
		const float randRoll = static_cast<float>(nextRandU24()) * (1.0f / 16777216.0f);
		const uint32_t batchOrder = m_nextOrder++;

		// Small shared strike humanization (subtle, keeps close mics locked)
		const float hum = std::clamp(p.humanize, 0.0f, 1.0f);
		const float strikePitchCents = nextRandBipolar() * (5.0f * hum);
		const float strikeGainMul = std::pow(10.0f, (nextRandBipolar() * (0.6f * hum)) / 20.0f);
		const float strikeResMod = nextRandBipolar() * (0.04f * hum);

		const bool hasKeyIndex = !patch->keyRegionIndices.empty();
		const uint32_t beginIter = hasKeyIndex ? patch->keyRegionOffsets[static_cast<size_t>(mappedKey)] : 0u;
		const uint32_t endIter = hasKeyIndex
			? patch->keyRegionOffsets[static_cast<size_t>(mappedKey + 1)]
			: static_cast<uint32_t>(patch->regions.size());

		for (uint32_t iter = beginIter; iter < endIter; ++iter)
		{
			const int idx = hasKeyIndex ? patch->keyRegionIndices[iter] : static_cast<int>(iter);
			const auto& r = patch->regions[static_cast<size_t>(idx)];
			if (r.trigger != trig) { continue; }
			if (!hasKeyIndex && (mappedKey < r.lokey || mappedKey > r.hikey)) { continue; }
			if (curvedVel < r.lovel || curvedVel > r.hivel) { continue; }
			if (patch->isDrumKit && p.pieceMix[static_cast<size_t>(std::min<int>(r.drumPiece, kNumPieces - 1))].mute)
			{
				continue;
			}
			if (r.seqLength > 1)
			{
				const int pos = 1 + static_cast<int>(rrStep % static_cast<uint32_t>(r.seqLength));
				if (pos != r.seqPosition) { continue; }
			}
			if (randRoll < r.lorand || (r.hirand < 1.0f ? (randRoll >= r.hirand) : (randRoll > 1.0f)))
			{
				continue;
			}
			if (!regionMatchesCcAndSw(r)) { continue; }

			enforceChokeAndPolyphony(r, mappedKey, batchOrder);

			const int slot = allocateVoiceSlot();
			Voice& v = m_voices[static_cast<size_t>(slot)];
			v = Voice{};
			v.active = true;
			v.tag = tag;
			v.order = batchOrder;
			v.rawKey = rawKey;
			v.mappedKey = mappedKey;
			v.vel127 = curvedVel;
			v.regionIndex = idx;
			v.group = r.group;
			v.offBy = r.offBy;
			v.offModeFast = r.offModeFast;
			v.drumPiece = r.drumPiece;
			v.loopMode = (trig == SfzTriggerMode::Release) ? SfzLoopMode::OneShot : r.loopMode;
			v.playPos = static_cast<double>(std::max(0, r.offset));
			v.notePan = notePan;
			v.humanizePitchCents = strikePitchCents;
			v.humanizeRes = strikeResMod;

			// Velocity tracking + region dB volume
			const float velNorm = static_cast<float>(curvedVel) / 127.0f;
			const float velTrack = std::clamp(r.ampVeltrack * 0.01f, 0.0f, 1.0f);
			const float velGain = (1.0f - velTrack) + velTrack * velNorm;
			const float regGain = std::pow(10.0f, std::clamp(r.volumeDb, -48.0f, 24.0f) / 20.0f);
			const float relGain = (trig == SfzTriggerMode::Release) ? 0.55f : 1.0f;
			v.baseGain = velGain * regGain * strikeGainMul * relGain;

			if (hatCloseScale < 0.99f && trig == SfzTriggerMode::Attack)
			{
				// Continuous half-open e-drum hi-hat tightening: preserve crisp stick attack,
				// then auto-release proportionally to CC4 pedal closure even for one-shot kits.
				v.autoReleaseAfterHold = true;
				v.holdOverrideSec = 0.020f + 0.040f * hatCloseScale;
				v.releaseTimeSec = 0.050f + 0.480f * hatCloseScale;
				v.envStage = (r.ampegAttack > 0.0005f) ? EnvStage::Attack : EnvStage::Hold;
			}
			else
			{
				v.envStage = (r.ampegAttack > 0.0005f) ? EnvStage::Attack
					: ((r.ampegHold > 0.0005f) ? EnvStage::Hold
					: ((r.ampegDecay > 0.0005f) ? EnvStage::Decay : EnvStage::Sustain));
				v.releaseTimeSec = std::max(0.004f, r.ampegRelease);
			}
			v.envLevel = (v.envStage == EnvStage::Attack) ? 0.0f : 1.0f;

			// Also record immediate hit telemetry so ultra-short UI polls see every strike
			const size_t dp = static_cast<size_t>(std::min<int>(r.drumPiece, kNumPieces - 1));
			const float hitLvl = velNorm;
			const float prevP = m_pieceActivity[dp].load(std::memory_order_relaxed);
			if (hitLvl > prevP) { m_pieceActivity[dp].store(hitLvl, std::memory_order_relaxed); }
			const size_t mk = static_cast<size_t>(std::clamp(mappedKey, 0, 127));
			const float prevK = m_keyActivity[mk].load(std::memory_order_relaxed);
			if (hitLvl > prevK) { m_keyActivity[mk].store(hitLvl, std::memory_order_relaxed); }
		}
	}

	void triggerReleaseSamples(
		int rawKey, int mappedKey, int vel127, float notePan, const Params& p) noexcept
	{
		triggerRegionsForKey(
			0u, rawKey, mappedKey, vel127, notePan, SfzTriggerMode::Release, 1.0f, p);
	}

	void decayTelemetry(
		float blockDecay,
		const std::array<float, kNumPieces>& piecePeak,
		const std::array<float, 128>& keyPeak) noexcept
	{
		for (int i = 0; i < kNumPieces; ++i)
		{
			const float prev = m_pieceActivity[static_cast<size_t>(i)].load(std::memory_order_relaxed) * blockDecay;
			m_pieceActivity[static_cast<size_t>(i)].store(std::max(prev, piecePeak[static_cast<size_t>(i)]), std::memory_order_relaxed);
		}
		for (int k = 0; k < 128; ++k)
		{
			const float prev = m_keyActivity[static_cast<size_t>(k)].load(std::memory_order_relaxed) * blockDecay;
			m_keyActivity[static_cast<size_t>(k)].store(std::max(prev, keyPeak[static_cast<size_t>(k)]), std::memory_order_relaxed);
		}
	}

	std::array<Voice, kMaxVoices> m_voices{};
	std::array<HeldNote, 128> m_heldNotes{};
	std::array<uint8_t, 128> m_cc{};
	std::array<uint32_t, 128> m_rrCounters{};
	bool m_receivedCc4 = false;
	bool m_hatPedalClosed = false;
	uint32_t m_samplesSinceNote44 = 100000u;
	int m_activeKeyswitch = -1;
	const MultiSamplerPatch* m_lastPatch = nullptr;
	uint32_t m_rngState = 0x5A17D39Bu;
	uint32_t m_nextOrder = 1u;

	// Cached sample-rate dependent master DSP coefficients
	double m_cachedSr = 0.0;
	float m_smoothAlpha = 0.002f;
	float m_fastAtk = 0.03f;
	float m_fastRel = 0.002f;
	float m_slowAtk = 0.001f;
	float m_slowRel = 0.0002f;
	float m_roomDamp = 0.5f;
	std::array<float, 4> m_erTapsL{};
	std::array<float, 4> m_erTapsR{};
	int m_roomTailSamplesLeft = 0;

	// Master Punch & Studio Room Ambience
	float m_punchEnvFast = 0.0f;
	float m_punchEnvSlow = 0.0f;
	std::array<float, kRoomBufSize> m_roomBufL{};
	std::array<float, kRoomBufSize> m_roomBufR{};
	int m_roomWriteIdx = 0;
	float m_roomLpL = 0.0f;
	float m_roomLpR = 0.0f;
	float m_smoothGain = 1.0f;
	float m_smoothWidth = 1.0f;

	// Lock-free UI telemetry
	std::array<std::atomic<float>, kNumPieces> m_pieceActivity{};
	std::array<std::atomic<float>, 128> m_keyActivity{};
	std::atomic<int> m_activeVoicesAtomic{0};
	std::atomic<int> m_lastMidiKey{-1};
	std::atomic<int> m_lastMidiVel{0};
	std::atomic<int> m_cc4Atomic{0};
	std::atomic<bool> m_sustainAtomic{false};
	std::atomic<bool> m_chokeFlashAtomic{false};
};

} // namespace lmms

#endif // OPENLOOPS_MULTISAMPLER_DSP_H
