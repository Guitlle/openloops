/*
 * ChorusFlangerEffect.h - RT-safe 3-in-1 Chorus, Flanger, and Phaser plugin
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

#ifndef OPENLOOPS_CHORUS_FLANGER_EFFECT_H
#define OPENLOOPS_CHORUS_FLANGER_EFFECT_H

#include "ChorusFlangerControls.h"
#include "ChorusFlangerDsp.h"
#include "Effect.h"

namespace lmms
{

class ChorusFlangerEffect : public Effect
{
public:
	ChorusFlangerEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~ChorusFlangerEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	ChorusFlangerControls& modControls() { return m_controls; }
	const StereoChorusFlangerDsp& dsp() const noexcept { return m_dsp; }

private:
	ChorusFlangerControls m_controls;
	StereoChorusFlangerDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_CHORUS_FLANGER_EFFECT_H
