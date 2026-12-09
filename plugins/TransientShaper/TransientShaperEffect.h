/*
 * TransientShaperEffect.h - RT-safe Dual-Envelope Transient Processor plugin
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

#ifndef OPENLOOPS_TRANSIENT_SHAPER_EFFECT_H
#define OPENLOOPS_TRANSIENT_SHAPER_EFFECT_H

#include "Effect.h"
#include "TransientShaperControls.h"
#include "TransientShaperDsp.h"

namespace lmms
{

class TransientShaperEffect : public Effect
{
public:
	TransientShaperEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~TransientShaperEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	TransientShaperControls& shaperControls() { return m_controls; }
	const StereoTransientShaperDsp& dsp() const noexcept { return m_dsp; }

private:
	TransientShaperControls m_controls;
	StereoTransientShaperDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_TRANSIENT_SHAPER_EFFECT_H
