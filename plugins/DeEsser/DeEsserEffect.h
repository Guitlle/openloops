/*
 * DeEsserEffect.h - RT-safe Vocal De-Esser plugin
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

#ifndef OPENLOOPS_DEESSER_EFFECT_H
#define OPENLOOPS_DEESSER_EFFECT_H

#include "DeEsserControls.h"
#include "DeEsserDsp.h"
#include "Effect.h"

namespace lmms
{

class DeEsserEffect : public Effect
{
public:
	DeEsserEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~DeEsserEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	DeEsserControls& deEsserControls() { return m_controls; }
	const StereoDeEsserDsp& dsp() const noexcept { return m_dsp; }

private:
	DeEsserControls m_controls;
	StereoDeEsserDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_DEESSER_EFFECT_H
