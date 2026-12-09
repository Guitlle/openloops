/*
 * GrooveShaperEffect.h - Tempo-Synced Volume Ducking & Time/Pitch Shaper Effect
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

#ifndef OPENLOOPS_GROOVE_SHAPER_EFFECT_H
#define OPENLOOPS_GROOVE_SHAPER_EFFECT_H

#include "Effect.h"
#include "GrooveShaperControls.h"
#include "GrooveShaperDsp.h"

namespace lmms
{

class GrooveShaperEffect : public Effect
{
public:
	GrooveShaperEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~GrooveShaperEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;
	ProcessStatus processAudioBufferImpl(AudioBuffer& inOut) override;

	EffectControls* controls() override { return &m_controls; }
	const GrooveShaperDsp& dsp() const noexcept { return m_dsp; }

private:
	float computeTransportPhase(const GrooveShaperParams& p) const noexcept;

	GrooveShaperControls m_controls;
	GrooveShaperDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_GROOVE_SHAPER_EFFECT_H
