/*
 * LimiterEffect.h - Lookahead True-Peak Brickwall Limiter & LUFS Meter Effect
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

#ifndef OPENLOOPS_LIMITER_EFFECT_H
#define OPENLOOPS_LIMITER_EFFECT_H

#include "Effect.h"
#include "LimiterControls.h"
#include "LimiterDsp.h"

namespace lmms
{

class LimiterEffect : public Effect
{
public:
	LimiterEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~LimiterEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;
	f_cnt_t latencySamples() const override { return static_cast<f_cnt_t>(m_dsp.lookaheadSamples()); }

	EffectControls* controls() override { return &m_controls; }
	const LimiterDsp& dsp() const noexcept { return m_dsp; }
	void resetMeters() noexcept { m_dsp.requestMeterReset(); }

private:
	LimiterControls m_controls;
	LimiterDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_LIMITER_EFFECT_H
