/*
 * VocoderEffect.h - RT-safe 32-Band Channel Vocoder with Live Mic, Aux 3/4 Sidechain & Internal Carrier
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

#ifndef OPENLOOPS_VOCODER_EFFECT_H
#define OPENLOOPS_VOCODER_EFFECT_H

#include <array>
#include <atomic>
#include <vector>

#include "Effect.h"
#include "VocoderControls.h"
#include "VocoderDsp.h"

namespace lmms
{

class VocoderEffect : public Effect
{
public:
	VocoderEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~VocoderEffect() override = default;

	ProcessStatus processAudioBufferImpl(AudioBuffer& inOut) override;
	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	VocoderControls& vocoderControls() { return m_controls; }
	const VocoderDsp& dsp() const noexcept { return m_dsp; }

protected:
	void onEnabledChanged() override;

private:
	ProcessStatus processWithAux(SampleFrame* trackBuf, const SampleFrame* auxBuf, f_cnt_t frames);

	VocoderControls m_controls;
	VocoderDsp m_dsp;
	std::vector<SampleFrame> m_auxBuffer;
	std::array<float, VocoderDsp::kMaxBands> m_bandEqScratch{};
	std::atomic<bool> m_pendingReset{false};
};

} // namespace lmms

#endif // OPENLOOPS_VOCODER_EFFECT_H
