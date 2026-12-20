/*
 * EffectChain.cpp - class for processing and effects chain
 *
 * Copyright (c) 2006-2008 Danny McRae <khjklujn/at/users.sourceforge.net>
 * Copyright (c) 2008-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "EffectChain.h"

#include <algorithm>
#include <cassert>
#include <cmath>

#include <QDomDocument>
#include <QDomElement>
#include <QHash>
#include <QStringList>

#include "AudioBuffer.h"
#include "DummyEffect.h"
#include "Effect.h"
#include "GuiApplication.h"
#include "TextFloat.h"
#include "embed.h"

namespace lmms
{

namespace
{

QHash<int, float> parseLadspaPorts(const QDomElement& effectData)
{
	QHash<int, float> ports;
	const QDomElement ctrl = effectData.firstChildElement(QStringLiteral("ladspacontrols"));
	if (ctrl.isNull()) { return ports; }

	QDomNode n = ctrl.firstChild();
	while (!n.isNull())
	{
		if (n.isElement())
		{
			const QDomElement pe = n.toElement();
			const QString tag = pe.nodeName();
			if (tag.startsWith(QLatin1String("port")))
			{
				bool okIdx = false;
				const int idx = tag.mid(4).toInt(&okIdx);
				if (okIdx)
				{
					bool okVal = false;
					const float val = pe.attribute(QStringLiteral("data")).toFloat(&okVal);
					if (okVal) { ports.insert(idx, val); }
				}
			}
		}
		n = n.nextSibling();
	}
	return ports;
}

void applyConvertedControls(Effect* fx, const QHash<QString, QString>& attrs, const QDomElement& origEffectData, float wetOverride = -1.0f)
{
	if (!fx || !fx->controls()) { return; }

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	doc.appendChild(root);
	QDomElement el = fx->controls()->saveState(doc, root);
	for (auto it = attrs.cbegin(); it != attrs.cend(); ++it)
	{
		el.setAttribute(it.key(), it.value());
	}
	fx->controls()->restoreState(el);

	if (origEffectData.hasAttribute(QStringLiteral("on")))
	{
		fx->setEnabled(origEffectData.attribute(QStringLiteral("on")).toInt() != 0);
	}
	if (wetOverride >= 0.0f)
	{
		fx->wetDryModel()->setValue(std::clamp(wetOverride, 0.0f, 1.0f));
	}
	else if (origEffectData.hasAttribute(QStringLiteral("wet")))
	{
		fx->wetDryModel()->setValue(std::clamp(origEffectData.attribute(QStringLiteral("wet")).toFloat(), 0.0f, 1.0f));
	}
}

Effect* tryConvertLadspaEffect(EffectChain* chain, const QDomElement& effectData, const EffectKey& key, bool& shouldSkip)
{
	shouldSkip = false;
	const QString plugin = key.attributes.value(QStringLiteral("plugin")).trimmed().toLower();
	const QString file = key.attributes.value(QStringLiteral("file")).trimmed().toLower();
	const QString combined = plugin + QLatin1Char(' ') + file;
	if (plugin.isEmpty() && file.isEmpty()) { return nullptr; }

	// Pure utility/obsolete LADSPA plugins with no audible loss when skipped
	if (plugin == QLatin1String("dcremove") || plugin == QLatin1String("tap_autopan")
		|| combined.contains(QLatin1String("dc_remove")))
	{
		shouldSkip = true;
		return nullptr;
	}

	const QHash<int, float> ports = parseLadspaPorts(effectData);
	auto portOr = [&](int idx, float fallback) -> float {
		return ports.contains(idx) ? ports.value(idx) : fallback;
	};
	const float origWet = effectData.hasAttribute(QStringLiteral("wet"))
		? std::clamp(effectData.attribute(QStringLiteral("wet")).toFloat(), 0.0f, 1.0f)
		: 0.35f;

	// 1. Reverbs -> ReverbSC (Airwindows Plate A)
	if (plugin == QLatin1String("plate2x2") || plugin == QLatin1String("reverb") || plugin == QLatin1String("freeverb3")
		|| combined.contains(QLatin1String("reverb")) || combined.contains(QLatin1String("plate"))
		|| combined.contains(QLatin1String("gverb")))
	{
		Effect* fx = Effect::instantiate("reverbsc", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		float size = 0.65f;
		float color = 6500.0f;
		float wet = origWet;
		if (plugin == QLatin1String("plate2x2"))
		{
			// CAPS Plate2x2: port02 = bandwidth, port03 = tail, port04 = damping, port05 = blend
			size = std::clamp(portOr(3, 0.65f), 0.15f, 0.95f);
			const float damp = std::clamp(portOr(4, 0.4f), 0.0f, 1.0f);
			color = std::clamp(12000.0f * (1.0f - 0.75f * damp), 1200.0f, 12000.0f);
			if (ports.contains(5)) { wet = std::clamp(origWet * portOr(5, 0.35f), 0.0f, 1.0f); }
		}
		else if (plugin == QLatin1String("freeverb3"))
		{
			size = std::clamp(portOr(3, 0.7f), 0.15f, 0.95f);
			const float damp = std::clamp(portOr(4, 0.5f), 0.0f, 1.0f);
			color = std::clamp(12000.0f * (1.0f - 0.75f * damp), 1200.0f, 12000.0f);
		}
		applyConvertedControls(fx, {
			{QStringLiteral("mode"), QStringLiteral("2")},
			{QStringLiteral("size"), QString::number(size, 'f', 3)},
			{QStringLiteral("color"), QString::number(color, 'f', 1)},
			{QStringLiteral("low_cut"), QStringLiteral("160")},
			{QStringLiteral("pre_delay"), QStringLiteral("12")}
		}, effectData, wet);
		return fx;
	}

	// 2. Delays -> Delay
	if (plugin == QLatin1String("vintagedelay") || plugin == QLatin1String("tap_stereo_echo") || plugin == QLatin1String("fbdelay_5s")
		|| combined.contains(QLatin1String("delay")) || combined.contains(QLatin1String("echo")))
	{
		Effect* fx = Effect::instantiate("delay", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		float delaySec = 0.25f;
		float feedback = 0.40f;
		bool pingPong = true;
		if (plugin == QLatin1String("tap_stereo_echo"))
		{
			delaySec = std::clamp(portOr(0, 250.0f) / 1000.0f, 0.02f, 2.0f);
			feedback = std::clamp(portOr(1, 40.0f) / 100.0f, 0.0f, 0.85f);
			pingPong = (portOr(4, 1.0f) >= 0.5f);
		}
		else if (plugin == QLatin1String("fbdelay_5s"))
		{
			delaySec = std::clamp(portOr(0, 0.25f), 0.02f, 2.0f);
			feedback = std::clamp(portOr(1, 0.4f), 0.0f, 0.85f);
		}
		else if (plugin == QLatin1String("vintagedelay"))
		{
			feedback = std::clamp(portOr(5, 0.45f), 0.0f, 0.85f);
			delaySec = 0.25f;
		}
		applyConvertedControls(fx, {
			{QStringLiteral("DelayTimeSamples_syncmode"), QStringLiteral("0")},
			{QStringLiteral("DelayTimeSamples"), QString::number(delaySec, 'f', 4)},
			{QStringLiteral("FeebackAmount"), QString::number(feedback, 'f', 3)},
			{QStringLiteral("PingPong"), pingPong ? QStringLiteral("1") : QStringLiteral("0")},
			{QStringLiteral("HpFreq"), QStringLiteral("200")},
			{QStringLiteral("LpFreq"), QStringLiteral("5000")}
		}, effectData, std::min(origWet, 0.45f));
		return fx;
	}

	// 3. Limiters -> Limiter
	if (plugin == QLatin1String("hardlimiter") || plugin == QLatin1String("fastlookaheadlimiter")
		|| combined.contains(QLatin1String("limit")))
	{
		Effect* fx = Effect::instantiate("limiter", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		const float ceilingDb = std::clamp(portOr(0, -1.0f), -24.0f, 0.0f);
		applyConvertedControls(fx, {
			{QStringLiteral("ceiling"), QString::number(ceilingDb, 'f', 2)},
			{QStringLiteral("release"), QStringLiteral("80")}
		}, effectData, 1.0f);
		return fx;
	}

	// 4. Compressors -> Compressor
	if (combined.contains(QLatin1String("compress")) || plugin == QLatin1String("sc4") || plugin == QLatin1String("sc1"))
	{
		Effect* fx = Effect::instantiate("compressor", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }
		applyConvertedControls(fx, {}, effectData, origWet);
		return fx;
	}

	// 5. Chorus / Flanger / Phaser -> ChorusFlanger
	if (plugin == QLatin1String("phaserii") || plugin == QLatin1String("phaseri")
		|| plugin == QLatin1String("tap_chorusflanger") || plugin == QLatin1String("multichorus")
		|| combined.contains(QLatin1String("phaser")) || combined.contains(QLatin1String("flang"))
		|| combined.contains(QLatin1String("chorus")))
	{
		Effect* fx = Effect::instantiate("chorusflanger", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		const bool isFlanger = combined.contains(QLatin1String("phaser")) || combined.contains(QLatin1String("flang"));
		const float rateHz = std::clamp(portOr(0, 0.6f), 0.05f, 8.0f);
		applyConvertedControls(fx, {
			{QStringLiteral("mode"), isFlanger ? QStringLiteral("1") : QStringLiteral("0")},
			{QStringLiteral("rate"), QString::number(rateHz, 'f', 2)},
			{QStringLiteral("depth"), QStringLiteral("0.5")},
			{QStringLiteral("feedback"), isFlanger ? QStringLiteral("0.45") : QStringLiteral("0.15")},
			{QStringLiteral("mix"), QStringLiteral("0.5")}
		}, effectData, origWet);
		return fx;
	}

	// 6. EQs / ToneStack / Cabinet -> ParametricEq
	if (plugin == QLatin1String("eq2x2") || plugin == QLatin1String("eq") || plugin == QLatin1String("tonestack")
		|| combined.contains(QLatin1String("eq")) || combined.contains(QLatin1String("cabinet"))
		|| combined.contains(QLatin1String("filter")))
	{
		Effect* fx = Effect::instantiate("parametriceq", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		QHash<QString, QString> attrs;
		if (plugin == QLatin1String("eq2x2") || plugin == QLatin1String("eq"))
		{
			// CAPS Eq/Eq2x2: ports 02..11 are 10 octave bands (31Hz..16kHz) in dB;
			// map 8 representative bands cleanly to ParametricEq b0..b7.
			static constexpr float kFreqs[8] = { 63.0f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f };
			static constexpr int kPortIdx[8] = { 3, 4, 5, 6, 7, 8, 9, 10 };
			for (int b = 0; b < 8; ++b)
			{
				const QString pfx = QStringLiteral("b%1_").arg(b);
				const float gainDb = std::clamp(portOr(kPortIdx[b], 0.0f), -18.0f, 18.0f);
				attrs.insert(pfx + QStringLiteral("on"), std::fabs(gainDb) > 0.25f ? QStringLiteral("1") : QStringLiteral("0"));
				attrs.insert(pfx + QStringLiteral("freq"), QString::number(kFreqs[b], 'f', 1));
				attrs.insert(pfx + QStringLiteral("gain"), QString::number(gainDb, 'f', 2));
				attrs.insert(pfx + QStringLiteral("q"), QStringLiteral("1.4"));
			}
		}
		else if (plugin == QLatin1String("tonestack"))
		{
			// CAPS ToneStack: bass/mid/treble (0..1 around 0.5)
			const float bassDb = (std::clamp(portOr(1, 0.5f), 0.0f, 1.0f) - 0.5f) * 16.0f;
			const float midDb = (std::clamp(portOr(2, 0.5f), 0.0f, 1.0f) - 0.5f) * 16.0f;
			const float trebleDb = (std::clamp(portOr(3, 0.5f), 0.0f, 1.0f) - 0.5f) * 16.0f;
			attrs.insert(QStringLiteral("b0_on"), QStringLiteral("1"));
			attrs.insert(QStringLiteral("b0_freq"), QStringLiteral("120"));
			attrs.insert(QStringLiteral("b0_gain"), QString::number(bassDb, 'f', 2));
			attrs.insert(QStringLiteral("b3_on"), QStringLiteral("1"));
			attrs.insert(QStringLiteral("b3_freq"), QStringLiteral("800"));
			attrs.insert(QStringLiteral("b3_gain"), QString::number(midDb, 'f', 2));
			attrs.insert(QStringLiteral("b6_on"), QStringLiteral("1"));
			attrs.insert(QStringLiteral("b6_freq"), QStringLiteral("4500"));
			attrs.insert(QStringLiteral("b6_gain"), QString::number(trebleDb, 'f', 2));
		}
		applyConvertedControls(fx, attrs, effectData, origWet);
		return fx;
	}

	// 7. Stereo Gain -> StereoUtility
	if (plugin == QLatin1String("amp_stereo") || plugin == QLatin1String("amp_mono"))
	{
		Effect* fx = Effect::instantiate("stereoutility", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		const float linGain = std::max(0.001f, portOr(0, 1.0f));
		const float gainDb = std::clamp(20.0f * std::log10(linGain), -60.0f, 24.0f);
		applyConvertedControls(fx, {
			{QStringLiteral("gain"), QString::number(gainDb, 'f', 2)}
		}, effectData, 1.0f);
		return fx;
	}

	// 8. Saturation / Overdrive / Amp Sims -> SoftClipper
	if (plugin == QLatin1String("clip") || plugin == QLatin1String("saturator")
		|| plugin == QLatin1String("ampiii") || plugin == QLatin1String("ampiv")
		|| plugin == QLatin1String("harmonicgen")
		|| combined.contains(QLatin1String("amp")) || combined.contains(QLatin1String("dist"))
		|| combined.contains(QLatin1String("drive")) || combined.contains(QLatin1String("tube"))
		|| combined.contains(QLatin1String("valve")) || combined.contains(QLatin1String("clip"))
		|| combined.contains(QLatin1String("sat")))
	{
		Effect* fx = Effect::instantiate("softclipper", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		float driveDb = 6.0f;
		if (plugin == QLatin1String("clip") || plugin == QLatin1String("ampiii") || plugin == QLatin1String("ampiv"))
		{
			driveDb = std::clamp(portOr(0, 6.0f), 0.0f, 24.0f);
		}
		applyConvertedControls(fx, {
			{QStringLiteral("drive"), QString::number(driveDb, 'f', 2)},
			{QStringLiteral("ceiling"), QStringLiteral("-0.5")},
			{QStringLiteral("auto_gain"), QStringLiteral("1")},
			{QStringLiteral("mix"), QStringLiteral("100")}
		}, effectData, origWet);
		return fx;
	}

	// 9. DeEsser -> DeEsser
	if (plugin == QLatin1String("tap_deesser") || combined.contains(QLatin1String("deess")))
	{
		Effect* fx = Effect::instantiate("deesser", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }

		const float threshDb = std::clamp(portOr(0, -18.0f), -50.0f, 0.0f);
		const float freqHz = std::clamp(portOr(1, 6000.0f), 2000.0f, 12000.0f);
		applyConvertedControls(fx, {
			{QStringLiteral("threshold"), QString::number(threshDb, 'f', 2)},
			{QStringLiteral("frequency"), QString::number(freqHz, 'f', 1)}
		}, effectData, origWet);
		return fx;
	}

	// 10. Noise Gate -> NoiseGate
	if (combined.contains(QLatin1String("gate")))
	{
		Effect* fx = Effect::instantiate("noisegate", chain, nullptr);
		if (!fx || !fx->isOkay()) { delete fx; return nullptr; }
		applyConvertedControls(fx, {}, effectData, origWet);
		return fx;
	}

	// Any remaining unmapped LADSPA plugin: skip cleanly instead of spawning a broken DummyEffect popup
	shouldSkip = true;
	return nullptr;
}

} // namespace


EffectChain::EffectChain( Model * _parent ) :
	Model( _parent ),
	SerializingObject(),
	m_enabledModel( false, nullptr, tr( "Effects enabled" ) )
{
}




EffectChain::~EffectChain()
{
	clear();
}




void EffectChain::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	m_enabledModel.saveSettings( _doc, _this, "enabled" );
	_this.setAttribute("numofeffects", static_cast<int>(m_effects.size()));

	for( Effect* effect : m_effects)
	{
		if (auto dummy = dynamic_cast<DummyEffect*>(effect)) { _this.appendChild(dummy->originalPluginData()); }
		else
		{
			QDomElement ef = effect->saveState( _doc, _this );
			ef.setAttribute( "name", QString::fromUtf8( effect->descriptor()->name ) );
			ef.appendChild( effect->key().saveXML( _doc ) );
		}
	}
}




void EffectChain::loadSettings( const QDomElement & _this )
{
	clear();

	const int plugin_cnt = _this.attribute( "numofeffects" ).toInt();

	EffectList stagedEffects;
	if (plugin_cnt > 0)
	{
		stagedEffects.reserve(static_cast<size_t>(plugin_cnt));
	}

	QDomNode node = _this.firstChild();
	int fx_loaded = 0;
	QStringList convertedNotices;
	while( !node.isNull() && fx_loaded < plugin_cnt )
	{
		if( node.isElement() && node.nodeName() == "effect" )
		{
			QDomElement effectData = node.toElement();

			const QString name = effectData.attribute( "name" );
			EffectKey key( effectData.elementsByTagName( "key" ).item( 0 ).toElement() );

			// Convert legacy LADSPA effects directly to native OpenLoops equivalents before
			// attempting Plugin::instantiate("ladspaeffect") so no missing-plugin warning is raised.
			Effect* e = nullptr;
			if (name == QLatin1String("ladspaeffect"))
			{
				bool shouldSkip = false;
				e = tryConvertLadspaEffect(this, effectData, key, shouldSkip);
				const QString ladspaName = key.attributes.value(QStringLiteral("plugin")).trimmed();
				if (e && !ladspaName.isEmpty())
				{
					convertedNotices << QStringLiteral("%1 → %2").arg(ladspaName, e->displayName());
				}
				if (shouldSkip)
				{
					++fx_loaded;
					node = node.nextSibling();
					continue;
				}
			}

			if (!e)
			{
				e = Effect::instantiate( name.toUtf8(), this, &key );

				if( e != nullptr && e->isOkay() && e->nodeName() == node.nodeName() )
				{
					e->restoreState( effectData );
				}
				else
				{
					delete e;
					e = new DummyEffect( parentModel(), effectData );
				}
			}

			stagedEffects.push_back( e );
			++fx_loaded;
		}
		node = node.nextSibling();
	}

	if (auto* ae = Engine::audioEngine())
	{
		ae->requestChangeInModel();
		m_effects = std::move(stagedEffects);
		m_enabledModel.loadSettings( _this, "enabled" );
		ae->doneChangeInModel();
	}
	else
	{
		m_effects = std::move(stagedEffects);
		m_enabledModel.loadSettings( _this, "enabled" );
	}

	if (!convertedNotices.isEmpty() && gui::getGUI() != nullptr)
	{
		gui::TextFloat::displayMessage(
			tr("Legacy LADSPA FX Converted"),
			convertedNotices.join(QStringLiteral(", ")),
			embed::getIconPixmap("whatsthis", 24, 24),
			3000);
	}

	emit dataChanged();
}




void EffectChain::appendEffect( Effect * _effect )
{
	Engine::audioEngine()->requestChangeInModel();
	m_effects.push_back(_effect);
	Engine::audioEngine()->doneChangeInModel();

	m_enabledModel.setValue( true );

	emit dataChanged();
}




void EffectChain::removeEffect( Effect * _effect )
{
	Engine::audioEngine()->requestChangeInModel();

	auto found = std::ranges::find(m_effects, _effect);
	if( found == m_effects.end() )
	{
		Engine::audioEngine()->doneChangeInModel();
		return;
	}
	m_effects.erase( found );

	Engine::audioEngine()->doneChangeInModel();

	if (m_effects.empty())
	{
		m_enabledModel.setValue( false );
	}

	emit dataChanged();
}




void EffectChain::moveDown( Effect * _effect )
{
	if (_effect != m_effects.back())
	{
		auto it = std::ranges::find(m_effects, _effect);
		assert(it != m_effects.end());
		std::swap(*std::next(it), *it);
	}
}




void EffectChain::moveUp( Effect * _effect )
{
	if (_effect != m_effects.front())
	{
		auto it = std::ranges::find(m_effects, _effect);
		assert(it != m_effects.end());
		std::swap(*std::prev(it), *it);
	}
}




bool EffectChain::processAudioBuffer(AudioBuffer& buffer)
{
	if( m_enabledModel.value() == false )
	{
		return false;
	}

	bool moreEffects = false;
	for (Effect* effect : m_effects)
	{
		moreEffects |= effect->processAudioBuffer(buffer);
	}

	return moreEffects;
}




void EffectChain::clear()
{
	emit aboutToClear();

	Engine::audioEngine()->requestChangeInModel();

	while (m_effects.size())
	{
		auto e = m_effects[m_effects.size() - 1];
		m_effects.pop_back();
		delete e;
	}

	Engine::audioEngine()->doneChangeInModel();

	m_enabledModel.setValue( false );
}

f_cnt_t EffectChain::latencySamples() const
{
	if (!m_enabledModel.value()) { return 0; }
	f_cnt_t total = 0;
	for (const Effect* effect : m_effects)
	{
		if (effect && effect->isEnabled() && effect->isOkay() && !effect->dontRun())
		{
			total += std::max<f_cnt_t>(0, effect->latencySamples());
		}
	}
	return total;
}

} // namespace lmms
