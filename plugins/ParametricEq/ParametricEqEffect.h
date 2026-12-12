/*
 * ParametricEqEffect.h - RT-safe 8-band Dynamic Visual Parametric EQ audio effect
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

#ifndef OPENLOOPS_PARAMETRIC_EQ_EFFECT_H
#define OPENLOOPS_PARAMETRIC_EQ_EFFECT_H

#include <array>
#include <atomic>

#include "Effect.h"
#include "ParametricEqBiquad.h"
#include "ParametricEqControls.h"

namespace lmms
{

class ParametricEqEffect : public Effect
{
public:
	ParametricEqEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~ParametricEqEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	ParametricEqControls& eqControls() { return m_controls; }

	const LockFreeSpectrumTap& preSpectrumTap() const noexcept { return m_preTap; }
	const LockFreeSpectrumTap& postSpectrumTap() const noexcept { return m_postTap; }

	//! Resonance-hunter hold-to-solo audition (-1 = off, 0..7 = audition band index).
	void setSoloBand(int bandIdx) noexcept
	{
		const int v = (bandIdx >= 0 && bandIdx < ParametricEqControls::kNumBands) ? bandIdx : -1;
		m_soloBand.store(v, std::memory_order_release);
	}
	int soloBand() const noexcept { return m_soloBand.load(std::memory_order_acquire); }

	//! Wait-free real-time dynamic gain excursion (dB) for band visualization.
	float bandLiveDynamicGainDb(int bandIdx) const noexcept
	{
		if (bandIdx < 0 || bandIdx >= ParametricEqControls::kNumBands) { return 0.0f; }
		return m_bands[static_cast<size_t>(bandIdx)].liveDynamicGainDb();
	}

private:
	ParametricEqControls m_controls;
	std::array<StereoBiquadBand, ParametricEqControls::kNumBands> m_bands;
	StereoBiquadBand m_soloFilter;
	std::atomic<int> m_soloBand{-1};
	int m_prevSoloBand = -1;
	float m_smoothedOutLinear = 1.0f;
	LockFreeSpectrumTap m_preTap;
	LockFreeSpectrumTap m_postTap;
};

} // namespace lmms

#endif // OPENLOOPS_PARAMETRIC_EQ_EFFECT_H
