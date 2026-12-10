/*
 * ReverbSC.cpp - A native reverb based on an algorithm by Sean Costello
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

#include "ReverbSC.h"

#include "embed.h"
#include "lmms_math.h"
#include "plugin_export.h"

#include <algorithm>
#include <cmath>

namespace lmms
{


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT reverbsc_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"ReverbSC",
	QT_TRANSLATE_NOOP( "PluginBrowser", "Multi-mode reverb: Sean Costello FDN + Airwindows Galactic, Plate A & ClearCoat (MIT)" ),
	"Paul Batchelor, Chris Johnson (Airwindows)",
	0x0123,
	Plugin::Type::Effect,
	new PixmapLoader("lmms-plugin-logo"),
	nullptr,
	nullptr,
} ;

}

ReverbSCEffect::ReverbSCEffect( Model* parent, const Descriptor::SubPluginFeatures::Key* key ) :
	Effect( &reverbsc_plugin_descriptor, parent, key ),
	m_reverbSCControls( this ),
	m_galactic( std::make_unique<airwindows::GalacticReverb>() ),
	m_kPlateA( std::make_unique<airwindows::KPlateAReverb>() ),
	m_clearCoat( std::make_unique<airwindows::ClearCoatReverb>() )
{
	sp_create(&sp);
	sp->sr = Engine::audioEngine()->outputSampleRate();

	sp_revsc_create(&revsc);
	sp_revsc_init(sp, revsc);

	sp_dcblock_create(&dcblk[0]);
	sp_dcblock_create(&dcblk[1]);

	sp_dcblock_init(sp, dcblk[0], 1);
	sp_dcblock_init(sp, dcblk[1], 1);

	// Default to a natural 30% wet / 70% dry insert blend instead of 100% wet wash
	wetDryModel()->setInitValue(0.30f);

	initAuxState(static_cast<float>(sp->sr));
}

ReverbSCEffect::~ReverbSCEffect()
{
	sp_revsc_destroy(&revsc);
	sp_dcblock_destroy(&dcblk[0]);
	sp_dcblock_destroy(&dcblk[1]);
	sp_destroy(&sp);
}

void ReverbSCEffect::initAuxState(float sr)
{
	const float safeSr = std::max(8000.0f, sr);
	// Pre-allocate ring buffer for up to 150 ms pre-delay (+ safety margin)
	const size_t bufLen = static_cast<size_t>(std::ceil(0.160f * safeSr)) + 8;
	m_preDelayBuf.assign(bufLen, {0.0f, 0.0f});
	m_preDelayWrite = 0;

	m_hpZ1[0] = m_hpZ1[1] = 0.0f;
	m_hpZ2[0] = m_hpZ2[1] = 0.0f;
	m_duckEnv = 0.0f;
	m_lowCutHz = -1.0f;
	updateLowCutCoeffs(m_reverbSCControls.m_lowCutModel.value(), safeSr);

	if (m_galactic) { m_galactic->reset(static_cast<double>(safeSr)); }
	if (m_kPlateA) { m_kPlateA->reset(static_cast<double>(safeSr)); }
	if (m_clearCoat) { m_clearCoat->reset(static_cast<double>(safeSr)); }
}

void ReverbSCEffect::updateLowCutCoeffs(float freqHz, float sr)
{
	const float clamped = std::clamp(freqHz, 20.0f, 800.0f);
	if (std::abs(clamped - m_lowCutHz) < 0.1f) { return; }
	m_lowCutHz = clamped;

	if (m_lowCutHz <= 20.5f)
	{
		m_hpB0 = 1.0f; m_hpB1 = 0.0f; m_hpB2 = 0.0f;
		m_hpA1 = 0.0f; m_hpA2 = 0.0f;
		return;
	}

	const float w0 = 2.0f * 3.14159265358979323846f * m_lowCutHz / std::max(8000.0f, sr);
	const float cosW0 = std::cos(w0);
	const float sinW0 = std::sin(w0);
	const float alpha = sinW0 / 1.4142135623730951f; // Q = 0.7071 Butterworth
	const float a0 = 1.0f + alpha;
	m_hpB0 = ((1.0f + cosW0) * 0.5f) / a0;
	m_hpB1 = -(1.0f + cosW0) / a0;
	m_hpB2 = m_hpB0;
	m_hpA1 = (-2.0f * cosW0) / a0;
	m_hpA2 = (1.0f - alpha) / a0;
}

Effect::ProcessStatus ReverbSCEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	const float d = dryLevel();
	const float w = wetLevel();
	const float sr = std::max(8000.0f, static_cast<float>(sp->sr));

	const int mode = std::clamp(m_reverbSCControls.m_modeModel.value(), 0, 3);
	if (mode != m_lastMode)
	{
		m_lastMode = mode;
		if (mode == 1 && m_galactic) { m_galactic->reset(static_cast<double>(sr)); }
		else if (mode == 2 && m_kPlateA) { m_kPlateA->reset(static_cast<double>(sr)); }
		else if (mode == 3 && m_clearCoat) { m_clearCoat->reset(static_cast<double>(sr)); }
	}

	SPFLOAT tmpL, tmpR;
	SPFLOAT dcblkL, dcblkR;

	ValueBuffer * inGainBuf = m_reverbSCControls.m_inputGainModel.valueBuffer();
	ValueBuffer * sizeBuf = m_reverbSCControls.m_sizeModel.valueBuffer();
	ValueBuffer * colorBuf = m_reverbSCControls.m_colorModel.valueBuffer();
	ValueBuffer * outGainBuf = m_reverbSCControls.m_outputGainModel.valueBuffer();

	const float preDelayMs = std::clamp(m_reverbSCControls.m_preDelayModel.value(), 0.0f, 150.0f);
	const size_t preDelaySamples = static_cast<size_t>(std::round(preDelayMs * 0.001f * sr));
	const size_t preBufLen = m_preDelayBuf.size();

	const float lowCutHz = m_reverbSCControls.m_lowCutModel.value();
	updateLowCutCoeffs(lowCutHz, sr);
	const bool applyLowCut = (m_lowCutHz > 20.5f);

	const float widthScale = std::clamp(m_reverbSCControls.m_widthModel.value() * 0.01f, 0.0f, 2.0f);
	const float duckAmount = std::clamp(m_reverbSCControls.m_duckingModel.value(), 0.0f, 1.0f);
	const float duckAttCoeff = std::exp(-1.0f / std::max(1.0f, 0.005f * sr));
	const float duckRelCoeff = std::exp(-1.0f / std::max(1.0f, 0.180f * sr));

	for( f_cnt_t f = 0; f < frames; ++f )
	{
		const float dryL = buf[f][0];
		const float dryR = buf[f][1];
		auto s = std::array{dryL, dryR};

		const auto inGain = fastPow10f<SPFLOAT>(
			(inGainBuf ? inGainBuf->values()[f] : m_reverbSCControls.m_inputGainModel.value()) / 20.f);
		const auto outGain = fastPow10f<SPFLOAT>(
			(outGainBuf ? outGainBuf->values()[f] : m_reverbSCControls.m_outputGainModel.value()) / 20.f);

		s[0] *= inGain;
		s[1] *= inGain;

		// Pre-delay stage (zero delay when preDelaySamples == 0)
		if (preBufLen > 0)
		{
			m_preDelayBuf[m_preDelayWrite][0] = s[0];
			m_preDelayBuf[m_preDelayWrite][1] = s[1];
			if (preDelaySamples > 0)
			{
				const size_t clampedDelay = std::min(preDelaySamples, preBufLen - 1);
				const size_t readIdx = (m_preDelayWrite + preBufLen - clampedDelay) % preBufLen;
				s[0] = m_preDelayBuf[readIdx][0];
				s[1] = m_preDelayBuf[readIdx][1];
			}
			m_preDelayWrite = (m_preDelayWrite + 1) % preBufLen;
		}

		const float sizeVal = sizeBuf ? sizeBuf->values()[f] : m_reverbSCControls.m_sizeModel.value();
		const float colorVal = colorBuf ? colorBuf->values()[f] : m_reverbSCControls.m_colorModel.value();

		if (mode == 1 && m_galactic)
		{
			m_galactic->processSample(s[0], s[1], sizeVal, colorVal, tmpL, tmpR);
		}
		else if (mode == 2 && m_kPlateA)
		{
			m_kPlateA->processSample(s[0], s[1], sizeVal, colorVal, tmpL, tmpR);
		}
		else if (mode == 3 && m_clearCoat)
		{
			m_clearCoat->processSample(s[0], s[1], sizeVal, colorVal, tmpL, tmpR);
		}
		else
		{
			revsc->feedback = static_cast<SPFLOAT>(sizeVal);
			revsc->lpfreq = static_cast<SPFLOAT>(colorVal);
			sp_revsc_compute(sp, revsc, &s[0], &s[1], &tmpL, &tmpR);
		}

		sp_dcblock_compute(sp, dcblk[0], &tmpL, &dcblkL);
		sp_dcblock_compute(sp, dcblk[1], &tmpR, &dcblkR);

		float wetL = dcblkL;
		float wetR = dcblkR;

		// 12 dB/oct Butterworth Low-Cut HPF on wet signal
		if (applyLowCut)
		{
			const float outL = m_hpB0 * wetL + m_hpZ1[0];
			m_hpZ1[0] = m_hpB1 * wetL - m_hpA1 * outL + m_hpZ2[0];
			m_hpZ2[0] = m_hpB2 * wetL - m_hpA2 * outL;
			wetL = outL;

			const float outR = m_hpB0 * wetR + m_hpZ1[1];
			m_hpZ1[1] = m_hpB1 * wetR - m_hpA1 * outR + m_hpZ2[1];
			m_hpZ2[1] = m_hpB2 * wetR - m_hpA2 * outR;
			wetR = outR;
		}

		// M/S Stereo Width on wet signal (1.0 = original)
		if (std::abs(widthScale - 1.0f) > 1e-4f)
		{
			const float mid = 0.5f * (wetL + wetR);
			const float side = 0.5f * (wetL - wetR) * widthScale;
			wetL = mid + side;
			wetR = mid - side;
		}

		// Input Ducking on wet tail
		float duckGain = 1.0f;
		if (duckAmount > 0.001f)
		{
			const float dryAbs = std::max(std::abs(dryL), std::abs(dryR));
			const float coeff = (dryAbs > m_duckEnv) ? duckAttCoeff : duckRelCoeff;
			m_duckEnv = coeff * m_duckEnv + (1.0f - coeff) * dryAbs;
			duckGain = 1.0f / (1.0f + m_duckEnv * duckAmount * 12.0f);
		}
		else
		{
			m_duckEnv = 0.0f;
		}

		buf[f][0] = d * dryL + w * wetL * outGain * duckGain;
		buf[f][1] = d * dryR + w * wetR * outGain * duckGain;
	}

	return ProcessStatus::ContinueIfNotQuiet;
}

void ReverbSCEffect::changeSampleRate()
{
	// Change sr variable in Soundpipe. does not need to be destroyed
	sp->sr = Engine::audioEngine()->outputSampleRate();

	mutex.lock();
	sp_revsc_destroy(&revsc);
	sp_dcblock_destroy(&dcblk[0]);
	sp_dcblock_destroy(&dcblk[1]);

	sp_revsc_create(&revsc);
	sp_revsc_init(sp, revsc);

	sp_dcblock_create(&dcblk[0]);
	sp_dcblock_create(&dcblk[1]);

	sp_dcblock_init(sp, dcblk[0], 1);
	sp_dcblock_init(sp, dcblk[1], 1);

	initAuxState(static_cast<float>(sp->sr));
	mutex.unlock();
}

extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main( Model* parent, void* data )
{
	return new ReverbSCEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data)
	);
}

}


} // namespace lmms
