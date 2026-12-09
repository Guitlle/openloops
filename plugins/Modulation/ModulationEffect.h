/*
 * ModulationEffect.h - 4-in-1 Chorus, Dimension Expander, Flanger & Phaser Effect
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

#ifndef OPENLOOPS_MODULATION_EFFECT_H
#define OPENLOOPS_MODULATION_EFFECT_H

#include "Effect.h"
#include "ModulationControls.h"
#include "ModulationDsp.h"

namespace lmms
{

class ModulationEffect : public Effect
{
public:
	ModulationEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~ModulationEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	const ModulationDsp& dsp() const noexcept { return m_dsp; }

private:
	ModulationControls m_controls;
	ModulationDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_MODULATION_EFFECT_H
