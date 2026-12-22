/*
 * Ps1SpuEffect.h - Native PlayStation 1 SPU character & reverb effect plugin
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

#ifndef LMMS_PS1_SPU_EFFECT_H
#define LMMS_PS1_SPU_EFFECT_H

#include "Effect.h"
#include "Ps1SpuControls.h"
#include "Ps1SpuDsp.h"

#include <atomic>

namespace lmms
{

class Ps1SpuEffect : public Effect
{
public:
	Ps1SpuEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~Ps1SpuEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;
	EffectControls* controls() override { return &m_controls; }

protected:
	void onEnabledChanged() override;

private:
	Ps1SpuControls m_controls;
	Ps1SpuDsp m_dsp;
	std::atomic<bool> m_pendingReset{false};
	int m_tailSamplesRemaining = 0;

	friend class Ps1SpuControls;
};

} // namespace lmms

#endif // LMMS_PS1_SPU_EFFECT_H
