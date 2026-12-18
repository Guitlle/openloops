/*
 * DelayEffect.h - Modern Studio Delay Effect Plugin
 *
 * Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef DELAYEFFECT_H
#define DELAYEFFECT_H

#include <atomic>
#include <memory>

#include "DelayControls.h"
#include "Effect.h"

namespace lmms
{

class StereoDelay;

class DelayEffect : public Effect
{
public:
	DelayEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~DelayEffect() override;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_delayControls; }
	void changeSampleRate();
	void resetDelayState();

protected:
	void onEnabledChanged() override;

private:
	DelayControls m_delayControls;
	std::unique_ptr<StereoDelay> m_delay;
	std::atomic<bool> m_pendingReset{false};

	float m_cachedSr = 0.0f;
	float m_duckAttCoeff = 0.995f;
	float m_duckRelCoeff = 0.9998f;
	float m_paramSmoothCoeff = 0.004f;
	bool m_smoothInit = false;
	float m_smoothOutGain = 1.0f;
	float m_smoothModDepth = 0.0f;
	float m_duckEnv = 0.0f;

	// Quadrature phasor LFO (zero sin/cos per sample)
	float m_lfoCos = 1.0f;
	float m_lfoSin = 0.0f;

	// Active tail countdown for lossless auto-quit + idle CPU savings
	int m_tailSamplesRemaining = 0;
};

} // namespace lmms

#endif // DELAYEFFECT_H
