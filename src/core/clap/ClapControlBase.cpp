/*
 * ClapControlBase.cpp - Shared model/parameter/state bridge for CLAP instruments & effects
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

#include "ClapControlBase.h"

#include <cmath>

#include <QByteArray>
#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>

#include "AudioEngine.h"
#include "ClapManager.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

ClapControlBase::ClapControlBase(Model* ownerModel, const QString& pluginId)
	: m_ownerModel(ownerModel)
	, m_pluginId(pluginId)
{
	auto* ae = Engine::audioEngine();
	const double sr = ae ? static_cast<double>(ae->outputSampleRate()) : 44100.0;
	const uint32_t fpp = ae ? static_cast<uint32_t>(ae->framesPerPeriod()) : 256u;
	reload(sr, fpp);
}

ClapControlBase::~ClapControlBase()
{
	auto destroyOnMain = [this]() {
		std::unique_ptr<ClapPluginInstance> oldInstance;
		std::vector<ParamBinding> oldParams;
		{
			std::lock_guard<std::mutex> lock(m_rtMutex);
			if (m_instance)
			{
				m_instance->setParamChangedCallback(nullptr);
				m_instance->setParamRescanCallback(nullptr);
			}
			oldInstance = std::move(m_instance);
			oldParams = std::move(m_params);
			m_paramIndexById.clear();
			m_lastTweakedIndex.reset();
		}
		// Destroy outside m_rtMutex on the main thread
		oldInstance.reset();
		oldParams.clear();
	};

	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, destroyOnMain, Qt::BlockingQueuedConnection);
	}
	else
	{
		destroyOnMain();
	}
}

void ClapControlBase::reload(double sampleRate, uint32_t framesPerPeriod)
{
	// Per CLAP spec, create/init/activate/params/timer_support must execute on the main thread
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, sampleRate, framesPerPeriod]() {
			reload(sampleRate, framesPerPeriod);
		}, Qt::BlockingQueuedConnection);
		return;
	}

	std::unique_ptr<ClapPluginInstance> oldInstance;
	std::vector<ParamBinding> oldParams;
	{
		std::lock_guard<std::mutex> lock(m_rtMutex);
		if (m_instance)
		{
			m_instance->setParamChangedCallback(nullptr);
			m_instance->setParamRescanCallback(nullptr);
		}
		oldInstance = std::move(m_instance);
		oldParams = std::move(m_params);
		m_paramIndexById.clear();
		m_lastTweakedIndex.reset();
	}
	// Destroy previous plugin instance cleanly outside m_rtMutex
	oldInstance.reset();
	oldParams.clear();

	auto* mgr = Engine::getClapManager();
	if (!mgr || m_pluginId.isEmpty()) { return; }

	auto newInstance = mgr->createInstance(m_pluginId.toStdString());
	if (!newInstance || !newInstance->isValid()) { return; }

	const uint32_t maxFrames = std::max(framesPerPeriod, 64u);
	// Per CLAP spec, activate() runs on the main thread while start_processing()
	// must be called lazily on the audio thread before the first process() block.
	newInstance->activate(sampleRate, 1, maxFrames);

	{
		std::lock_guard<std::mutex> lock(m_rtMutex);
		m_instance = std::move(newInstance);
		buildParamModels();
	}
}

FloatModel* ClapControlBase::lastTweakedModel() const
{
	if (m_lastTweakedIndex && *m_lastTweakedIndex < m_params.size())
	{
		return m_params[*m_lastTweakedIndex].model.get();
	}
	return m_params.empty() ? nullptr : m_params.front().model.get();
}

QString ClapControlBase::lastTweakedParamName() const
{
	if (m_lastTweakedIndex && *m_lastTweakedIndex < m_params.size())
	{
		return QString::fromStdString(m_params[*m_lastTweakedIndex].info.name);
	}
	return m_params.empty() ? QString() : QString::fromStdString(m_params.front().info.name);
}

void ClapControlBase::recordLastTweaked(size_t index)
{
	if (index >= m_params.size()) { return; }
	m_lastTweakedIndex = index;
	if (m_lastTweakedCb)
	{
		m_lastTweakedCb(m_params[index].model.get(), QString::fromStdString(m_params[index].info.name));
	}
}

void ClapControlBase::buildParamModels()
{
	if (!m_instance) { return; }

	auto infos = m_instance->queryParams();
	m_params.reserve(infos.size());

	for (auto& info : infos)
	{
		if (info.isHidden()) { continue; }

		double curVal = info.defaultValue;
		m_instance->getParamValue(info.id, curVal);

		const float minV = static_cast<float>(info.minValue);
		const float maxV = static_cast<float>(info.maxValue > info.minValue ? info.maxValue : info.minValue + 1.0);
		const float step = info.isStepped() ? 1.0f : (maxV - minV) / 1000.0f;
		const float initV = static_cast<float>(std::clamp(curVal, info.minValue, info.maxValue));

		ParamBinding binding;
		binding.info = info;
		binding.model = std::make_unique<FloatModel>(
			initV, minV, maxV, step,
			m_ownerModel, QString::fromStdString(info.name));
		binding.lastSentValue = initV;

		const size_t idx = m_params.size();
		m_paramIndexById[info.id] = idx;
		auto* modelPtr = binding.model.get();
		m_params.push_back(std::move(binding));

		QObject::connect(modelPtr, &FloatModel::dataChanged, modelPtr, [this, idx]() {
			if (!m_updatingFromPlugin)
			{
				recordLastTweaked(idx);
			}
		});
	}

	// Sync parameter changes emitted from native CLAP plugin GUIs back to our FloatModels
	// and record them as the last-tweaked parameter for 1-click automation.
	m_instance->setParamChangedCallback([this](clap_id paramId, double value) {
		auto it = m_paramIndexById.find(paramId);
		if (it == m_paramIndexById.end() || it->second >= m_params.size()) { return; }
		const size_t idx = it->second;
		auto& binding = m_params[idx];
		const float fv = static_cast<float>(value);
		if (std::fabs(fv - binding.lastSentValue) > 1e-6f)
		{
			m_updatingFromPlugin = true;
			binding.lastSentValue = fv;
			if (binding.model) { binding.model->setValue(fv); }
			m_updatingFromPlugin = false;
			recordLastTweaked(idx);
		}
	});

	// Sync FloatModels when the plugin rescans parameter values (e.g. preset change in native UI)
	m_instance->setParamRescanCallback([this](clap_param_rescan_flags flags) {
		if ((flags & (CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_ALL)) != 0)
		{
			syncClapToModels();
		}
	});
}

void ClapControlBase::syncModelsToClap(f_cnt_t frames)
{
	if (!m_instance) { return; }

	for (auto& p : m_params)
	{
		if (p.info.isReadOnly()) { continue; }
		if (frames > 0)
		{
			if (const ValueBuffer* vb = p.model->valueBuffer())
			{
				const f_cnt_t n = std::min<f_cnt_t>(frames, static_cast<f_cnt_t>(vb->length()));
				const float* vals = vb->values();
				for (f_cnt_t f = 0; f < n; ++f)
				{
					const float v = vals[f];
					if (v != p.lastSentValue)
					{
						p.lastSentValue = v;
						m_instance->setParamValue(p.info.id, static_cast<double>(v), static_cast<uint32_t>(f));
					}
				}
				continue;
			}
		}

		const float v = p.model->value();
		if (v != p.lastSentValue)
		{
			p.lastSentValue = v;
			m_instance->setParamValue(p.info.id, static_cast<double>(v), 0);
		}
	}
}

void ClapControlBase::syncClapToModels()
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this]() {
			syncClapToModels();
		}, Qt::BlockingQueuedConnection);
		return;
	}

	if (!m_instance) { return; }
	m_updatingFromPlugin = true;
	for (auto& p : m_params)
	{
		double val = 0.0;
		if (m_instance->getParamValue(p.info.id, val))
		{
			const float fv = static_cast<float>(val);
			if (std::fabs(fv - p.lastSentValue) > 1e-6f)
			{
				p.lastSentValue = fv;
				p.model->setValue(fv);
			}
		}
	}
	m_updatingFromPlugin = false;
}

ClapTransportInfo ClapControlBase::currentTransport() const
{
	ClapTransportInfo info;
	if (auto* song = Engine::getSong())
	{
		info.tempo = static_cast<double>(song->getTempo());
		info.isPlaying = song->isPlaying();
		const auto& tsig = song->getTimeSigModel();
		info.tsigNum = static_cast<uint16_t>(std::max(1, tsig.getNumerator()));
		info.tsigDenom = static_cast<uint16_t>(std::max(1, tsig.getDenominator()));
		const double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / static_cast<double>(info.tsigNum);
		info.songPosBeats = static_cast<double>(song->getPlayPos().getTicks()) / ticksPerBeat;
		info.barNumber = song->getPlayPos().getBar();
		info.barStartBeats = static_cast<double>(info.barNumber) * static_cast<double>(info.tsigNum);
	}
	return info;
}

void ClapControlBase::saveClapSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, &doc, &parent]() {
			saveClapSettings(doc, parent);
		}, Qt::BlockingQueuedConnection);
		return;
	}

	parent.setAttribute("id", m_pluginId);

	for (const auto& p : m_params)
	{
		p.model->saveSettings(doc, parent, QString("param_%1").arg(p.info.id));
	}

	if (m_instance && m_instance->supportsState())
	{
		const auto stateBytes = m_instance->saveState();
		if (!stateBytes.empty())
		{
			const QByteArray raw(
				reinterpret_cast<const char*>(stateBytes.data()),
				static_cast<qsizetype>(stateBytes.size()));
			parent.setAttribute("clap_state", QString::fromLatin1(raw.toBase64()));
		}
	}
}

void ClapControlBase::loadClapSettings(const QDomElement& parent)
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, &parent]() {
			loadClapSettings(parent);
		}, Qt::BlockingQueuedConnection);
		return;
	}

	const QString savedId = parent.attribute("id");
	if (!savedId.isEmpty() && savedId != m_pluginId)
	{
		m_pluginId = savedId;
		auto* ae = Engine::audioEngine();
		const double sr = ae ? static_cast<double>(ae->outputSampleRate()) : 44100.0;
		const uint32_t fpp = ae ? static_cast<uint32_t>(ae->framesPerPeriod()) : 256u;
		reload(sr, fpp);
	}

	bool stateLoaded = false;
	if (m_instance && m_instance->supportsState() && parent.hasAttribute("clap_state"))
	{
		const QByteArray decoded = QByteArray::fromBase64(parent.attribute("clap_state").toLatin1());
		if (!decoded.isEmpty())
		{
			stateLoaded = m_instance->loadState(std::span<const uint8_t>(
				reinterpret_cast<const uint8_t*>(decoded.constData()),
				static_cast<size_t>(decoded.size())));
		}
	}

	m_updatingFromPlugin = true;
	for (auto& p : m_params)
	{
		const QString attrName = QString("param_%1").arg(p.info.id);
		if (parent.hasAttribute(attrName))
		{
			// Always load FloatModel XML so AutomationClip model IDs reconnect cleanly.
			p.model->loadSettings(parent, attrName);
		}

		if (stateLoaded && m_instance)
		{
			// Authoritative CLAP state already restored all internal params; sync our FloatModel
			// without flooding the RT event queue with hundreds of redundant setParamValue() calls.
			double curVal = p.model->value();
			if (m_instance->getParamValue(p.info.id, curVal))
			{
				const float fv = static_cast<float>(curVal);
				p.lastSentValue = fv;
				p.model->setValue(fv);
			}
			else
			{
				p.lastSentValue = p.model->value();
			}
		}
		else if (parent.hasAttribute(attrName) && m_instance)
		{
			p.lastSentValue = p.model->value();
			m_instance->setParamValue(p.info.id, static_cast<double>(p.lastSentValue), 0);
		}
	}
	m_updatingFromPlugin = false;
}

} // namespace lmms
