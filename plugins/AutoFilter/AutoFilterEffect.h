/*
 * AutoFilterEffect.h - RT-safe ZDF SVF Filter + LFO + Envelope Follower plugin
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

#ifndef OPENLOOPS_AUTO_FILTER_EFFECT_H
#define OPENLOOPS_AUTO_FILTER_EFFECT_H

#include "AutoFilterControls.h"
#include "AutoFilterDsp.h"
#include "Effect.h"

namespace lmms
{

class AutoFilterEffect : public Effect
{
public:
	AutoFilterEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~AutoFilterEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	AutoFilterControls& filterControls() { return m_controls; }
	const StereoAutoFilterDsp& dsp() const noexcept { return m_dsp; }

private:
	AutoFilterControls m_controls;
	StereoAutoFilterDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_AUTO_FILTER_EFFECT_H
