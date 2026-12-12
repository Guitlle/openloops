/*
 * Vst3ControlBase.cpp - Shared model/parameter/state bridge for VST3 instruments & effects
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

#include "Vst3ControlBase.h"

#include <algorithm>
#include <cmath>

#include <QByteArray>
#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>

#include "AudioEngine.h"
#include "Engine.h"
#include "ModulatorRack.h"
#include "Song.h"
#include "Vst3Manager.h"

namespace lmms
{

Vst3ControlBase::Vst3ControlBase(Model* ownerModel, const QString& pluginId)
	: m_ownerModel(ownerModel)
	, m_pluginId(pluginId)
{
	auto* ae = Engine::audioEngine();
	const double sr = ae ? static_cast<double>(ae->outputSampleRate()) : 44100.0;
	const uint32_t fpp = ae ? static_cast<uint32_t>(ae->framesPerPeriod()) : 256u;
	reload(sr, fpp);
}

Vst3ControlBase::~Vst3ControlBase()
{
	if (m_alive) { m_alive->store(false, std::memory_order_release); }
	m_lastTweakedCb = nullptr;

	auto destroyOnMain = [this]() {
		std::unique_ptr<Vst3PluginInstance> oldInstance;
		std::vector<ParamBinding> oldParams;
		{
			std::lock_guard<std::mutex> lock(m_rtMutex);
			if (m_instance)
			{
				m_instance->setParamChangedCallback(nullptr);
				m_instance->setParamEditStateCallback(nullptr);
				m_instance->setParamRescanCallback(nullptr);
			}
			oldInstance = std::move(m_instance);
			oldParams = std::move(m_params);
			m_paramIndexById.clear();
			m_lastTweakedIndex.reset();
		}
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

void Vst3ControlBase::reload(double sampleRate, uint32_t framesPerPeriod)
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, sampleRate, framesPerPeriod]() {
			reload(sampleRate, framesPerPeriod);
		}, Qt::BlockingQueuedConnection);
		return;
	}

	std::unique_ptr<Vst3PluginInstance> oldInstance;
	std::vector<ParamBinding> oldParams;
	{
		std::lock_guard<std::mutex> lock(m_rtMutex);
		if (m_instance)
		{
			m_instance->setParamChangedCallback(nullptr);
			m_instance->setParamEditStateCallback(nullptr);
			m_instance->setParamRescanCallback(nullptr);
		}
		oldInstance = std::move(m_instance);
		oldParams = std::move(m_params);
		m_paramIndexById.clear();
		m_lastTweakedIndex.reset();
	}
	oldInstance.reset();
	oldParams.clear();

	auto* mgr = Engine::getVst3Manager();
	if (!mgr || m_pluginId.isEmpty()) { return; }

	auto newInstance = mgr->createInstance(m_pluginId.toStdString());
	if (!newInstance || !newInstance->isValid()) { return; }

	const uint32_t maxFrames = std::max(framesPerPeriod, 64u);
	newInstance->activate(sampleRate, maxFrames);

	{
		std::lock_guard<std::mutex> lock(m_rtMutex);
		m_instance = std::move(newInstance);
		buildParamModels();
	}
}

void Vst3ControlBase::reconfigureAudio(double sampleRate, uint32_t framesPerPeriod)
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, sampleRate, framesPerPeriod]() {
			reconfigureAudio(sampleRate, framesPerPeriod);
		}, Qt::BlockingQueuedConnection);
		return;
	}

	if (!m_instance || !m_instance->isValid())
	{
		reload(sampleRate, framesPerPeriod);
		return;
	}

	const uint32_t maxFrames = std::max(framesPerPeriod, 64u);
	if (std::fabs(m_instance->sampleRate() - sampleRate) < 0.5
		&& maxFrames <= m_instance->maxFrames())
	{
		return;
	}

	std::lock_guard<std::mutex> lock(m_rtMutex);
	m_instance->activate(sampleRate, maxFrames);
}

FloatModel* Vst3ControlBase::lastTweakedModel() const
{
	if (m_lastTweakedIndex && *m_lastTweakedIndex < m_params.size())
	{
		return m_params[*m_lastTweakedIndex].model.get();
	}
	return m_params.empty() ? nullptr : m_params.front().model.get();
}

QString Vst3ControlBase::lastTweakedParamName() const
{
	if (m_lastTweakedIndex && *m_lastTweakedIndex < m_params.size())
	{
		return QString::fromStdString(m_params[*m_lastTweakedIndex].info.name);
	}
	return m_params.empty() ? QString() : QString::fromStdString(m_params.front().info.name);
}

void Vst3ControlBase::recordLastTweaked(size_t index)
{
	if (index >= m_params.size()) { return; }
	m_lastTweakedIndex = index;
	if (m_lastTweakedCb)
	{
		m_lastTweakedCb(m_params[index].model.get(), QString::fromStdString(m_params[index].info.name));
	}
	if (auto* router = ModulationRouter::instance())
	{
		router->notifyModelTweaked(m_params[index].model.get());
	}
	AutomatableModel::setLastTouchedModel(m_params[index].model.get());
	if (auto* song = Engine::getSong(); song && song->isAutomationRecordingActive())
	{
		if (auto* m = m_params[index].model.get())
		{
			song->recordLiveAutomationTouch(m, m->baseValue(), false);
		}
	}
}

void Vst3ControlBase::buildParamModels()
{
	if (!m_instance) { return; }

	auto infos = m_instance->queryParams();
	m_params.reserve(infos.size());

	for (auto& info : infos)
	{
		if (info.isHidden() || info.isProgramChange()) { continue; }

		double curVal = info.defaultValue;
		m_instance->getParamNormalized(info.id, curVal);

		const float step = info.isStepped()
			? (1.0f / static_cast<float>(info.stepCount))
			: 0.001f;
		const float initV = std::clamp(
			std::isfinite(curVal) ? static_cast<float>(curVal) : 0.0f,
			0.0f, 1.0f);

		ParamBinding binding;
		binding.info = info;
		binding.model = std::make_unique<FloatModel>(
			initV, 0.0f, 1.0f, step,
			m_ownerModel, QString::fromStdString(info.name));
		binding.lastSentValue = binding.model->baseValue();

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

	// Sync parameter edits originating from VST3 plugin UI (IComponentHandler::performEdit)
	m_instance->setParamChangedCallback([this](Steinberg::Vst::ParamID paramId, double value) {
		auto it = m_paramIndexById.find(paramId);
		if (it == m_paramIndexById.end() || it->second >= m_params.size()) { return; }
		const size_t idx = it->second;
		auto& binding = m_params[idx];
		const float fv = std::clamp(static_cast<float>(value), 0.0f, 1.0f);
		if (std::fabs(fv - binding.lastSentValue) > 1e-6f)
		{
			m_updatingFromPlugin = true;
			if (binding.model)
			{
				binding.model->setValue(fv, true);
				binding.lastSentValue = binding.model->baseValue();
			}
			else
			{
				binding.lastSentValue = fv;
			}
			m_updatingFromPlugin = false;
			recordLastTweaked(idx);
		}
	});

	// Wire VST3 beginEdit / endEdit gestures straight into Touch/Latch live automation hold tracking
	m_instance->setParamEditStateCallback([this](Steinberg::Vst::ParamID paramId, bool isEditing) {
		auto it = m_paramIndexById.find(paramId);
		if (it == m_paramIndexById.end() || it->second >= m_params.size()) { return; }
		const size_t idx = it->second;
		auto* m = m_params[idx].model.get();
		if (!m) { return; }

		if (auto* song = Engine::getSong())
		{
			song->setAutomationModelHeld(m, isEditing);
			if (isEditing && song->isAutomationRecordingActive())
			{
				song->recordLiveAutomationTouch(m, m->baseValue(), false);
			}
		}
		if (isEditing)
		{
			AutomatableModel::setLastTouchedModel(m);
		}
	});

	m_instance->setParamRescanCallback([this]() {
		syncVst3ToModels();
	});
}

void Vst3ControlBase::syncModelsToVst3(f_cnt_t frames)
{
	if (!m_instance) { return; }

	for (auto& p : m_params)
	{
		if (p.info.isReadOnly() || !p.model) { continue; }

		if (frames > 0)
		{
			if (const ValueBuffer* vb = p.model->valueBuffer())
			{
				const f_cnt_t n = std::min<f_cnt_t>(frames, static_cast<f_cnt_t>(vb->length()));
				const float* vals = vb->values();
				for (f_cnt_t f = 0; f < n; ++f)
				{
					const float v = std::clamp(vals[f], 0.0f, 1.0f);
					if (v != p.lastSentValue)
					{
						p.lastSentValue = v;
						m_instance->setParamNormalized(p.info.id, static_cast<double>(v), static_cast<int32_t>(f));
					}
				}
				continue;
			}
		}

		const float v = std::clamp(p.model->value(), 0.0f, 1.0f);
		if (v != p.lastSentValue)
		{
			p.lastSentValue = v;
			m_instance->setParamNormalized(p.info.id, static_cast<double>(v), 0);
		}
	}
}

void Vst3ControlBase::syncVst3ToModels()
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this]() {
			syncVst3ToModels();
		}, Qt::BlockingQueuedConnection);
		return;
	}

	if (!m_instance) { return; }
	m_updatingFromPlugin = true;
	for (auto& p : m_params)
	{
		double val = 0.0;
		if (m_instance->getParamNormalized(p.info.id, val))
		{
			const float fv = std::clamp(static_cast<float>(val), 0.0f, 1.0f);
			if (p.model && std::fabs(fv - p.lastSentValue) > 1e-6f)
			{
				p.model->setValue(fv, true);
				p.lastSentValue = p.model->baseValue();
			}
		}
	}
	m_updatingFromPlugin = false;
}

Vst3TransportInfo Vst3ControlBase::currentTransport() const
{
	Vst3TransportInfo info;
	if (auto* song = Engine::getSong())
	{
		info.tempo = static_cast<double>(song->getTempo());
		info.playing = song->isPlaying();
		const auto& tsig = song->getTimeSigModel();
		info.timeSigNum = std::max(1, tsig.getNumerator());
		info.timeSigDen = std::max(1, tsig.getDenominator());
		const double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / static_cast<double>(info.timeSigNum);
		info.projectTimeMusic = static_cast<double>(song->getPlayPos().getTicks()) / ticksPerBeat;
		info.barPositionMusic = static_cast<double>(song->getPlayPos().getBar()) * static_cast<double>(info.timeSigNum);
		const double sr = m_instance ? m_instance->sampleRate() : 44100.0;
		info.projectTimeSamples = static_cast<int64_t>(info.projectTimeMusic * (60.0 / std::max(1.0, info.tempo)) * sr);
	}
	return info;
}

void Vst3ControlBase::saveVst3Settings(QDomDocument& doc, QDomElement& parent) const
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, &doc, &parent]() {
			saveVst3Settings(doc, parent);
		}, Qt::BlockingQueuedConnection);
		return;
	}

	parent.setAttribute("id", m_pluginId);

	for (const auto& p : m_params)
	{
		if (p.model)
		{
			p.model->saveSettings(doc, parent, QString("param_%1").arg(p.info.id));
		}
	}

	if (m_instance && m_instance->isValid())
	{
		std::vector<uint8_t> compBytes;
		std::vector<uint8_t> ctrlBytes;
		if (m_instance->saveState(compBytes, ctrlBytes))
		{
			if (!compBytes.empty())
			{
				const QByteArray raw(
					reinterpret_cast<const char*>(compBytes.data()),
					static_cast<qsizetype>(compBytes.size()));
				parent.setAttribute("vst3_comp_state", QString::fromLatin1(raw.toBase64()));
			}
			if (!ctrlBytes.empty())
			{
				const QByteArray raw(
					reinterpret_cast<const char*>(ctrlBytes.data()),
					static_cast<qsizetype>(ctrlBytes.size()));
				parent.setAttribute("vst3_ctrl_state", QString::fromLatin1(raw.toBase64()));
			}
		}
	}
}

void Vst3ControlBase::loadVst3Settings(const QDomElement& parent)
{
	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(app, [this, &parent]() {
			loadVst3Settings(parent);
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
	if (m_instance && m_instance->isValid() && parent.hasAttribute("vst3_comp_state"))
	{
		const QByteArray compDecoded = QByteArray::fromBase64(parent.attribute("vst3_comp_state").toLatin1());
		const QByteArray ctrlDecoded = parent.hasAttribute("vst3_ctrl_state")
			? QByteArray::fromBase64(parent.attribute("vst3_ctrl_state").toLatin1())
			: QByteArray();

		if (!compDecoded.isEmpty())
		{
			stateLoaded = m_instance->loadState(
				std::span<const uint8_t>(
					reinterpret_cast<const uint8_t*>(compDecoded.constData()),
					static_cast<size_t>(compDecoded.size())),
				std::span<const uint8_t>(
					reinterpret_cast<const uint8_t*>(ctrlDecoded.constData()),
					static_cast<size_t>(ctrlDecoded.size())));
		}
	}

	m_updatingFromPlugin = true;
	for (auto& p : m_params)
	{
		if (!p.model) { continue; }
		const QString attrName = QString("param_%1").arg(p.info.id);
		const bool hasSavedParam = parent.hasAttribute(attrName) || !parent.firstChildElement(attrName).isNull();
		if (hasSavedParam)
		{
			p.model->loadSettings(parent, attrName);
		}

		if (stateLoaded && m_instance)
		{
			double curVal = p.model->baseValue();
			if (m_instance->getParamNormalized(p.info.id, curVal))
			{
				p.model->setValue(std::clamp(static_cast<float>(curVal), 0.0f, 1.0f), true);
			}
			p.lastSentValue = p.model->baseValue();
		}
		else if (hasSavedParam && m_instance)
		{
			p.lastSentValue = p.model->baseValue();
			m_instance->setParamNormalized(p.info.id, static_cast<double>(p.lastSentValue), 0);
		}
	}
	m_updatingFromPlugin = false;
}

} // namespace lmms
