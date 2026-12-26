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
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QThread>

#include "AudioEngine.h"
#include "ClapManager.h"
#include "Engine.h"
#include "JournallingObject.h"
#include "ModulatorRack.h"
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
	if (m_alive) { m_alive->store(false, std::memory_order_release); }
	m_lastTweakedCb = nullptr;
	m_presetChangedCb = nullptr;

	auto destroyOnMain = [this]() {
		std::unique_ptr<ClapPluginInstance> oldInstance;
		std::vector<ParamBinding> oldParams;
		{
			std::lock_guard<std::mutex> lock(m_rtMutex);
			if (m_instance)
			{
				m_instance->setParamChangedCallback(nullptr);
				m_instance->setParamRescanCallback(nullptr);
				m_instance->setPresetLoadedCallback(nullptr);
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
			m_instance->setPresetLoadedCallback(nullptr);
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

	const uint32_t maxFrames = std::max(framesPerPeriod, 1024u);
	// Per CLAP spec, activate() runs on the main thread while start_processing()
	// must be called lazily on the audio thread before the first process() block.
	newInstance->activate(sampleRate, 1, maxFrames);

	{
		std::lock_guard<std::mutex> lock(m_rtMutex);
		m_instance = std::move(newInstance);
		buildParamModels();
	}
}

void ClapControlBase::reconfigureAudio(double sampleRate, uint32_t framesPerPeriod)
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

	const uint32_t maxFrames = std::max(framesPerPeriod, 1024u);
	if (std::fabs(m_instance->sampleRate() - sampleRate) < 0.5
		&& maxFrames <= m_instance->maxFrames())
	{
		// Sample rate and buffer capacity already satisfy the request; keep instance,
		// loaded preset state, GUI, and FloatModels completely intact.
		return;
	}

	// Per CLAP spec, deactivate -> activate in place without destroying the plugin instance,
	// preserving preset/state, open plugin GUI, and all FloatModel/Automation/Modulator links.
	m_instance->activate(sampleRate, 1, maxFrames);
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

		const float minV = std::isfinite(info.minValue) ? static_cast<float>(info.minValue) : 0.0f;
		const float rawMaxV = std::isfinite(info.maxValue) ? static_cast<float>(info.maxValue) : minV + 1.0f;
		const float maxV = rawMaxV > minV ? rawMaxV : minV + 1.0f;
		const float step = info.isStepped() ? 1.0f : (maxV - minV) / 1000.0f;
		const float rawInitV = std::isfinite(curVal) ? static_cast<float>(curVal) : minV;
		const float initV = std::clamp(rawInitV, minV, maxV);

		ParamBinding binding;
		binding.info = info;
		binding.model = std::make_unique<FloatModel>(
			initV, minV, maxV, step,
			m_ownerModel, QString::fromStdString(info.name));
		binding.model->setParamKey(QStringLiteral("param_%1").arg(info.id));
		binding.lastSentValue = binding.model->baseValue();

		const size_t idx = m_params.size();
		m_paramIndexById[info.id] = idx;
		auto* modelPtr = binding.model.get();
		m_params.push_back(std::move(binding));

		QObject::connect(modelPtr, &FloatModel::dataChanged, modelPtr, [this, idx]() {
			m_paramsDirty.store(true, std::memory_order_release);
			if (!m_updatingFromPlugin)
			{
				recordLastTweaked(idx);
			}
		});
	}
	m_dynamicParamIndices.clear();
	m_dynamicParamIndices.reserve(64);
	m_paramsDirty.store(true, std::memory_order_release);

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
			// Pass isAutomated=true so plugin-originated parameter bursts (e.g. preset changes
			// in native GUIs with 500+ params) do not flood ProjectJournal with individual checkpoints.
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

	// Sync FloatModels when the plugin rescans parameter values (e.g. preset change in native UI)
	m_instance->setParamRescanCallback([this](clap_param_rescan_flags flags) {
		if ((flags & (CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_ALL)) != 0)
		{
			syncClapToModels();
		}
	});

	// Keep OpenLoops' preset bar synced when user switches presets inside the plugin's native GUI
	m_instance->setPresetLoadedCallback([this](uint32_t locationKind, const std::string& location, const std::string& loadKey) {
		QString displayName;
		if (locationKind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && !location.empty())
		{
			displayName = QFileInfo(QString::fromStdString(location)).completeBaseName();
		}
		else if (!loadKey.empty())
		{
			displayName = QString::fromStdString(loadKey);
		}
		if (!displayName.isEmpty())
		{
			m_currentPresetName = displayName;
			if (m_presetChangedCb) { m_presetChangedCb(m_currentPresetName); }
		}
	});
}

std::vector<ClapPresetInfo> ClapControlBase::availablePresets(bool forceRescan) const
{
	auto* mgr = Engine::getClapManager();
	if (!mgr || m_pluginId.isEmpty()) { return {}; }
	std::vector<ClapPresetInfo> presets = mgr->discoverPresets(m_pluginId.toStdString(), forceRescan);

	// Dexed (JUCE CLAP) embeds its active 32-voice DX7 cartridge inside its CLAP state XML.
	if (m_instance && m_instance->isValid() && m_instance->supportsState()
		&& m_pluginId.contains(QLatin1String("dexed"), Qt::CaseInsensitive))
	{
		const std::vector<uint8_t> stateBytes = m_instance->saveState();
		auto cartVoices = ClapManager::extractDexedCartridgePresets(stateBytes);
		presets.insert(presets.end(),
			std::make_move_iterator(cartVoices.begin()),
			std::make_move_iterator(cartVoices.end()));
	}
	return presets;
}

bool ClapControlBase::loadPreset(const ClapPresetInfo& preset)
{
	if (!m_instance || !m_instance->isValid()) { return false; }

	// Record a single undo checkpoint of the full plugin state before switching presets.
	if (auto* jo = dynamic_cast<JournallingObject*>(m_ownerModel))
	{
		jo->addJournalCheckPoint(
			QStringLiteral("Load Preset: %1").arg(QString::fromStdString(preset.name)),
			QStringLiteral("Plugin"));
	}

	bool ok = false;
	if (preset.source == ClapPresetInfo::Source::ClapNative)
	{
		if (m_instance->supportsPresetLoad())
		{
			ok = m_instance->loadPresetFromLocation(preset.locationKind, preset.location, preset.loadKey);
		}
	}
	else if (preset.source == ClapPresetInfo::Source::OpenLoopsState)
	{
		if (m_instance->supportsState() && !preset.location.empty())
		{
			QFile f(QString::fromStdString(preset.location));
			if (f.open(QIODevice::ReadOnly))
			{
				const QByteArray bytes = f.readAll();
				if (!bytes.isEmpty())
				{
					ok = m_instance->loadState(std::span<const uint8_t>(
						reinterpret_cast<const uint8_t*>(bytes.constData()),
						static_cast<size_t>(bytes.size())));
				}
			}
		}
	}
	else if (preset.source == ClapPresetInfo::Source::ObXfFxp)
	{
		if (m_instance->supportsState() && !preset.location.empty())
		{
			QFile f(QString::fromStdString(preset.location));
			if (f.open(QIODevice::ReadOnly))
			{
				const std::vector<uint8_t> stateBytes = ClapManager::convertObXfFxpToClapState(f.readAll());
				if (!stateBytes.empty())
				{
					ok = m_instance->loadState(stateBytes);
				}
			}
		}
	}
	else if (preset.source == ClapPresetInfo::Source::DexedCartridge)
	{
		if (preset.programIndex >= 0 && preset.programIndex < 128)
		{
			m_instance->pushMidi(0xC0, static_cast<uint8_t>(preset.programIndex), 0, 0);
			ok = true;
		}
	}

	if (ok)
	{
		syncClapToModels();
		m_currentPresetName = QString::fromStdString(preset.name);
		if (m_presetChangedCb) { m_presetChangedCb(m_currentPresetName); }
	}
	return ok;
}

bool ClapControlBase::saveUserPreset(const QString& presetName, QString* outPath)
{
	if (!m_instance || !m_instance->isValid() || !m_instance->supportsState() || m_pluginId.isEmpty())
	{
		return false;
	}
	const QString trimmed = presetName.trimmed();
	if (trimmed.isEmpty()) { return false; }

	const std::vector<uint8_t> bytes = m_instance->saveState();
	if (bytes.empty()) { return false; }

	const QString savedPath = ClapManager::saveUserPresetFile(m_pluginId.toStdString(), trimmed, bytes);
	if (savedPath.isEmpty()) { return false; }

	if (outPath) { *outPath = savedPath; }
	m_currentPresetName = QFileInfo(savedPath).completeBaseName();
	if (m_presetChangedCb) { m_presetChangedCb(m_currentPresetName); }
	return true;
}

void ClapControlBase::syncModelsToClap(f_cnt_t frames)
{
	if (!m_instance || m_params.empty()) { return; }

	auto syncOne = [&](ParamBinding& p) -> bool {
		if (p.info.isReadOnly() || !p.model) { return false; }

		const bool hasCtrl = (p.model->controllerConnection() != nullptr && p.model->useControllerValue());
		const ValueBuffer* vb = (frames > 0) ? p.model->valueBuffer() : nullptr;
		const float modNorm = p.info.isModulatable() ? p.model->modulationOffsetNorm() : 0.0f;
		const bool isDynamic = hasCtrl || (vb != nullptr) || (std::fabs(modNorm) > 1e-7f)
			|| (std::fabs(p.lastSentModAmount) > 1e-7);

		if (p.info.isModulatable())
		{
			if (frames > 0 && hasCtrl)
			{
				for (f_cnt_t f = 0; f < frames; ++f)
				{
					const float bv = p.model->baseValue(f);
					if (bv != p.lastSentValue)
					{
						p.lastSentValue = bv;
						m_instance->setParamValue(p.info.id, static_cast<double>(bv), static_cast<uint32_t>(f));
					}
				}
			}
			else
			{
				const float baseV = p.model->baseValue();
				if (baseV != p.lastSentValue)
				{
					p.lastSentValue = baseV;
					m_instance->setParamValue(p.info.id, static_cast<double>(baseV), 0);
				}
			}
			const double modAmount = static_cast<double>(modNorm) * (p.info.maxValue - p.info.minValue);
			if (std::fabs(modAmount - p.lastSentModAmount) > 1e-7)
			{
				p.lastSentModAmount = modAmount;
				m_instance->pushParamMod(p.info.id, modAmount, -1, -1, -1, 0);
			}
			return isDynamic;
		}

		if (vb != nullptr)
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
			return isDynamic;
		}

		const float v = p.model->value();
		if (v != p.lastSentValue)
		{
			p.lastSentValue = v;
			m_instance->setParamValue(p.info.id, static_cast<double>(v), 0);
		}
		return isDynamic;
	};

	const bool fullScan = m_paramsDirty.exchange(false, std::memory_order_acq_rel)
		|| ((++m_syncDivider & 15u) == 0u);
	if (fullScan)
	{
		m_dynamicParamIndices.clear();
		for (size_t i = 0; i < m_params.size(); ++i)
		{
			if (syncOne(m_params[i]) && m_dynamicParamIndices.size() < m_dynamicParamIndices.capacity())
			{
				m_dynamicParamIndices.push_back(i);
			}
		}
	}
	else
	{
		for (const size_t idx : m_dynamicParamIndices)
		{
			if (idx < m_params.size())
			{
				syncOne(m_params[idx]);
			}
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
				p.model->setValue(fv, true);
				p.lastSentValue = p.model->baseValue();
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
	if (!m_currentPresetName.isEmpty())
	{
		parent.setAttribute("preset_name", m_currentPresetName);
	}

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

	if (parent.hasAttribute("preset_name"))
	{
		m_currentPresetName = parent.attribute("preset_name");
		if (m_presetChangedCb) { m_presetChangedCb(m_currentPresetName); }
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
		const bool hasSavedParam = parent.hasAttribute(attrName) || !parent.firstChildElement(attrName).isNull();
		if (hasSavedParam)
		{
			// Always load FloatModel XML (attribute OR child element) so AutomationClip and ModulatorRack model IDs reconnect cleanly.
			p.model->loadSettings(parent, attrName);
		}

		if (stateLoaded && m_instance)
		{
			// Authoritative CLAP state already restored all internal params; sync our FloatModel
			// without flooding the RT event queue with hundreds of redundant setParamValue() calls.
			double curVal = p.model->baseValue();
			if (m_instance->getParamValue(p.info.id, curVal))
			{
				const float fv = static_cast<float>(curVal);
				p.model->setValue(fv, true);
				p.lastSentValue = p.model->baseValue();
			}
			else
			{
				p.lastSentValue = p.model->baseValue();
			}
		}
		else if (hasSavedParam && m_instance)
		{
			p.lastSentValue = p.model->baseValue();
			m_instance->setParamValue(p.info.id, static_cast<double>(p.lastSentValue), 0);
		}
	}
	m_updatingFromPlugin = false;
}

} // namespace lmms
