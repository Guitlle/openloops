/*
 * SoftClipperEffect.h - Oversampled Soft/Hard Clipper & Saturator Effect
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

#ifndef OPENLOOPS_SOFT_CLIPPER_EFFECT_H
#define OPENLOOPS_SOFT_CLIPPER_EFFECT_H

#include "Effect.h"
#include "SoftClipperControls.h"
#include "SoftClipperDsp.h"

namespace lmms
{

class SoftClipperEffect : public Effect
{
public:
	SoftClipperEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~SoftClipperEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	const SoftClipperDsp& dsp() const noexcept { return m_dsp; }

private:
	SoftClipperControls m_controls;
	SoftClipperDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_SOFT_CLIPPER_EFFECT_H
