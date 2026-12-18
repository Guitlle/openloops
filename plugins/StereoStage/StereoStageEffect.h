/*
 * StereoStageEffect.h - Flagship Multiband Imager, Modern Stereoizer & 2D Psychoacoustic Stage plugin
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

#ifndef OPENLOOPS_STEREO_STAGE_EFFECT_H
#define OPENLOOPS_STEREO_STAGE_EFFECT_H

#include <atomic>
#include <vector>

#include "Effect.h"
#include "StereoStageControls.h"
#include "StereoStageDsp.h"

namespace lmms
{

class StereoStageEffect : public Effect
{
public:
	StereoStageEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~StereoStageEffect() override = default;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override { return &m_controls; }
	StereoStageControls& stageControls() { return m_controls; }
	const StereoStageDsp& dsp() const noexcept { return m_dsp; }

protected:
	void onEnabledChanged() override;

private:
	StereoStageControls m_controls;
	StereoStageDsp m_dsp;
	std::vector<SampleFrame> m_dryScratch;
	std::atomic<bool> m_pendingReset{false};
	int m_tailSamplesRemaining = 0;
};

} // namespace lmms

#endif // OPENLOOPS_STEREO_STAGE_EFFECT_H
