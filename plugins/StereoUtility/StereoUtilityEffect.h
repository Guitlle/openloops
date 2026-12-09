/*
 * StereoUtilityEffect.h - RT-safe Gain, Pan, Width & Mono-Bass Utility plugin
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

#ifndef OPENLOOPS_STEREO_UTILITY_EFFECT_H
#define OPENLOOPS_STEREO_UTILITY_EFFECT_H

#include "Effect.h"
#include "StereoUtilityControls.h"
#include "StereoUtilityDsp.h"

namespace lmms
{

class StereoUtilityEffect : public Effect
{
public:
	StereoUtilityEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~StereoUtilityEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	StereoUtilityControls& utilityControls() { return m_controls; }
	const StereoUtilityDsp& dsp() const noexcept { return m_dsp; }

private:
	StereoUtilityControls m_controls;
	StereoUtilityDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_STEREO_UTILITY_EFFECT_H
