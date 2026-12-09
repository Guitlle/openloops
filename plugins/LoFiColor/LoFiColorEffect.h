/*
 * LoFiColorEffect.h - Retro Texture / Lo-Fi Multi-FX Effect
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

#ifndef OPENLOOPS_LOFI_COLOR_EFFECT_H
#define OPENLOOPS_LOFI_COLOR_EFFECT_H

#include "Effect.h"
#include "LoFiColorControls.h"
#include "LoFiColorDsp.h"

namespace lmms
{

class LoFiColorEffect : public Effect
{
public:
	LoFiColorEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~LoFiColorEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	const LoFiColorDsp& dsp() const noexcept { return m_dsp; }

private:
	LoFiColorControls m_controls;
	LoFiColorDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_LOFI_COLOR_EFFECT_H
