/*
 * RerverbSC.h - Reverb algorithm by Sean Costello
 *
 * Copyright (c) 2017 Paul Batchelor
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */


#ifndef REVERBSC_H
#define REVERBSC_H

#include "AirwindowsReverbs.h"
#include "Effect.h"
#include "ReverbSCControls.h"

#include <array>
#include <memory>
#include <vector>

extern "C" {
    #include "base.h"
    #include "revsc.h"
    #include "dcblock.h"
}


namespace lmms
{


class ReverbSCEffect : public Effect
{
public:
	ReverbSCEffect( Model* parent, const Descriptor::SubPluginFeatures::Key* key );
	~ReverbSCEffect() override;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override
	{
		return &m_reverbSCControls;
	}

	void changeSampleRate();

private:
	void initAuxState( float sr );
	void updateLowCutCoeffs( float freqHz, float sr );

	ReverbSCControls m_reverbSCControls;
	sp_data *sp;
	sp_revsc *revsc;
	sp_dcblock *dcblk[2];
	QMutex mutex;

	// Pre-allocated Airwindows MIT reverb engines (zero RT heap allocations)
	std::unique_ptr<airwindows::GalacticReverb> m_galactic;
	std::unique_ptr<airwindows::KPlateAReverb> m_kPlateA;
	std::unique_ptr<airwindows::ClearCoatReverb> m_clearCoat;
	int m_lastMode = 0;

	// Pre-delay stereo ring buffer (up to 150 ms)
	std::vector<std::array<float, 2>> m_preDelayBuf;
	size_t m_preDelayWrite = 0;

	// 2nd-order Butterworth HPF on wet output
	float m_lowCutHz = -1.0f;
	float m_hpB0 = 1.0f, m_hpB1 = 0.0f, m_hpB2 = 0.0f;
	float m_hpA1 = 0.0f, m_hpA2 = 0.0f;
	float m_hpZ1[2] = { 0.0f, 0.0f };
	float m_hpZ2[2] = { 0.0f, 0.0f };

	// Input ducking envelope follower
	float m_duckEnv = 0.0f;

	friend class ReverbSCControls;
} ;


} // namespace lmms

#endif
