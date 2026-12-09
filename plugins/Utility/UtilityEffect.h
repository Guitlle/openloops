/*
 * UtilityEffect.h - Stereo, Mid/Side, Bass Mono & Gain Staging Utility Effect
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

#ifndef OPENLOOPS_UTILITY_EFFECT_H
#define OPENLOOPS_UTILITY_EFFECT_H

#include "Effect.h"
#include "UtilityControls.h"
#include "UtilityDsp.h"

namespace lmms
{

class UtilityEffect : public Effect
{
public:
	UtilityEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~UtilityEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	const UtilityDsp& dsp() const noexcept { return m_dsp; }

private:
	UtilityControls m_controls;
	UtilityDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_UTILITY_EFFECT_H
