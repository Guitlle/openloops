/*
 * TunerEffect.h - RT-safe Real-Time Chromatic Pitch Tuner plugin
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

#ifndef OPENLOOPS_TUNER_EFFECT_H
#define OPENLOOPS_TUNER_EFFECT_H

#include "Effect.h"
#include "TunerControls.h"
#include "TunerDsp.h"

namespace lmms
{

class TunerEffect : public Effect
{
public:
	TunerEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~TunerEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	TunerControls& tunerControls() { return m_controls; }
	const StereoTunerDsp& dsp() const noexcept { return m_dsp; }

private:
	TunerControls m_controls;
	StereoTunerDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_TUNER_EFFECT_H
