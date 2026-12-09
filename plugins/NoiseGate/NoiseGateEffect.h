/*
 * NoiseGateEffect.h - RT-safe Noise Gate & Expander plugin with Aux 3/4 Sidechain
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

#ifndef OPENLOOPS_NOISE_GATE_EFFECT_H
#define OPENLOOPS_NOISE_GATE_EFFECT_H

#include <vector>

#include "Effect.h"
#include "NoiseGateControls.h"
#include "NoiseGateDsp.h"

namespace lmms
{

class NoiseGateEffect : public Effect
{
public:
	NoiseGateEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~NoiseGateEffect() override = default;

	ProcessStatus processAudioBufferImpl(AudioBuffer& inOut) override;
	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	NoiseGateControls& gateControls() { return m_controls; }
	const StereoNoiseGateDsp& dsp() const noexcept { return m_dsp; }

private:
	ProcessStatus processWithSidechain(SampleFrame* buf, const SampleFrame* sidechain, const f_cnt_t frames);

	NoiseGateControls m_controls;
	StereoNoiseGateDsp m_dsp;
	std::vector<SampleFrame> m_sidechainInput;
};

} // namespace lmms

#endif // OPENLOOPS_NOISE_GATE_EFFECT_H
