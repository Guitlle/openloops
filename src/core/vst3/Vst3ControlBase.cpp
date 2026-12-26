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
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QMetaObject>
#include <QThread>

#include "AudioEngine.h"
#include "Engine.h"
#include "JournallingObject.h"
#include "ModulatorRack.h"
#include "Song.h"
#include "Vst3Manager.h"
#include "Vst3PresetFile.h"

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
	m_presetChangedCb = nullptr;
	m_instanceReloadedCb = nullptr;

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
	m_presetCacheValid = false;

	auto notifyReloaded = [this]() {
		if (m_instanceReloadedCb) { m_instanceReloadedCb(); }
	};

	auto* mgr = Engine::getVst3Manager();
	if (!mgr || m_pluginId.isEmpty()) { notifyReloaded(); return; }

	auto newInstance = mgr->createInstance(m_pluginId.toStdString());
	if (!newInstance || !newInstance->isValid()) { notifyReloaded(); return; }

	const uint32_t maxFrames = std::max(framesPerPeriod, 64u);
	newInstance->activate(sampleRate, maxFrames);

	{
		std::lock_guard<std::mutex> lock(m_rtMutex);
		m_instance = std::move(newInstance);
		buildParamModels();
	}
	notifyReloaded();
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
	if (!m_instance || m_params.empty()) { return; }

	auto syncOne = [&](ParamBinding& p) -> bool {
		if (p.info.isReadOnly() || !p.model) { return false; }

		const ValueBuffer* vb = (frames > 0) ? p.model->valueBuffer() : nullptr;
		const bool hasCtrl = (p.model->controllerConnection() != nullptr && p.model->useControllerValue());
		const bool isDynamic = hasCtrl || (vb != nullptr) || (std::fabs(p.model->modulationOffsetNorm()) > 1e-7f);

		if (vb != nullptr)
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
			return isDynamic;
		}

		const float v = std::clamp(p.model->value(), 0.0f, 1.0f);
		if (v != p.lastSentValue)
		{
			p.lastSentValue = v;
			m_instance->setParamNormalized(p.info.id, static_cast<double>(v), 0);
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
	if (!m_currentPresetName.isEmpty())
	{
		parent.setAttribute("vst3_preset", m_currentPresetName);
	}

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
			std::lock_guard<std::mutex> lock(m_rtMutex);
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

	setCurrentPresetName(parent.attribute("vst3_preset"));
}

void Vst3ControlBase::setCurrentPresetName(const QString& name)
{
	if (name == m_currentPresetName) { return; }
	m_currentPresetName = name;
	if (m_presetChangedCb) { m_presetChangedCb(m_currentPresetName); }
}

QString Vst3ControlBase::userPresetDirectory() const
{
	QString vendor;
	QString name = m_pluginId;
	if (auto* mgr = Engine::getVst3Manager())
	{
		if (const auto* info = mgr->getPluginInfo(m_pluginId.toStdString()))
		{
			vendor = QString::fromStdString(info->vendor);
			name = QString::fromStdString(info->name);
		}
	}
	if (vendor.trimmed().isEmpty()) { vendor = QStringLiteral("Unknown"); }
	return Vst3PresetFile::userPresetDir(vendor, name);
}

std::vector<Vst3PresetInfo> Vst3ControlBase::availablePresets(bool forceRescan) const
{
	if (m_presetCacheValid && !forceRescan) { return m_presetCache; }

	std::vector<Vst3PresetInfo> out;
	if (!m_instance || !m_instance->isValid()) { return out; }

	QString vendor;
	QString name = m_pluginId;
	if (auto* mgr = Engine::getVst3Manager())
	{
		if (const auto* info = mgr->getPluginInfo(m_pluginId.toStdString()))
		{
			vendor = QString::fromStdString(info->vendor);
			name = QString::fromStdString(info->name);
		}
	}
	if (vendor.trimmed().isEmpty()) { vendor = QStringLiteral("Unknown"); }
	const std::string creator = vendor.toStdString();

	// 1) Factory programs exposed through IUnitInfo program lists / program-change parameters
	for (const auto& list : m_instance->programLists())
	{
		if (!list.hasProgramParam) { continue; }
		const std::string category = list.name.empty() ? std::string("Factory") : list.name;
		for (size_t i = 0; i < list.programNames.size(); ++i)
		{
			Vst3PresetInfo p;
			p.source = Vst3PresetInfo::Source::FactoryProgram;
			p.name = list.programNames[i].empty()
				? ("Program " + std::to_string(i + 1))
				: list.programNames[i];
			p.category = category;
			p.creator = creator;
			p.listId = list.id;
			p.programIndex = static_cast<int32_t>(i);
			out.push_back(std::move(p));
		}
	}

	// 2) .vstpreset files from the standard Linux preset folders + the bundle's own presets
	const QString userDir = QDir::cleanPath(Vst3PresetFile::userPresetDir(vendor, name));
	const QStringList dirs = Vst3PresetFile::presetSearchDirs(
		vendor, name, QString::fromStdString(m_instance->bundlePath()));
	QStringList seen;
	std::vector<Vst3PresetInfo> files;
	for (const QString& dirPath : dirs)
	{
		const QDir baseDir(dirPath);
		if (!baseDir.exists()) { continue; }
		const bool isUser = QDir::cleanPath(dirPath) == userDir;

		QStringList paths;
		QDirIterator it(dirPath, {QStringLiteral("*.vstpreset")}, QDir::Files | QDir::Readable,
			QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
		while (it.hasNext()) { paths.append(it.next()); }
		paths.sort(Qt::CaseInsensitive);

		for (const QString& path : paths)
		{
			const QFileInfo fi(path);
			const QString canonical = fi.canonicalFilePath();
			if (canonical.isEmpty() || seen.contains(canonical)) { continue; }
			seen.append(canonical);

			Vst3PresetData data;
			if (!Vst3PresetFile::read(path, data)) { continue; }
			if (!data.classId.empty()
				&& QString::fromStdString(data.classId).compare(m_pluginId, Qt::CaseInsensitive) != 0)
			{
				continue; // preset belongs to another class in a multi-plugin bundle
			}

			const QString relDir = baseDir.relativeFilePath(fi.absolutePath());
			Vst3PresetInfo p;
			p.source = Vst3PresetInfo::Source::PresetFile;
			p.name = fi.completeBaseName().toStdString();
			p.category = (relDir.isEmpty() || relDir == QStringLiteral("."))
				? std::string(isUser ? "User" : "Factory presets")
				: relDir.toStdString();
			p.creator = creator;
			p.location = fi.absoluteFilePath().toStdString();
			p.isUser = isUser;
			files.push_back(std::move(p));
		}
	}
	out.insert(out.end(), std::make_move_iterator(files.begin()), std::make_move_iterator(files.end()));

	m_presetCache = out;
	m_presetCacheValid = true;
	return out;
}

bool Vst3ControlBase::loadPreset(const Vst3PresetInfo& preset)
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
	if (preset.source == Vst3PresetInfo::Source::FactoryProgram)
	{
		std::vector<double> before(m_params.size(), 0.0);
		for (size_t i = 0; i < m_params.size(); ++i)
		{
			m_instance->getParamNormalized(m_params[i].info.id, before[i]);
		}

		ok = m_instance->selectProgram(preset.listId, preset.programIndex);
		if (ok)
		{
			// The controller applied the program; forward every value it changed to the
			// processor too, so plugins that only handle programs in the controller stay in sync.
			for (size_t i = 0; i < m_params.size(); ++i)
			{
				double after = before[i];
				if (m_instance->getParamNormalized(m_params[i].info.id, after)
					&& std::fabs(after - before[i]) > 1e-9)
				{
					m_instance->setParamNormalized(m_params[i].info.id, after, 0);
				}
			}
		}
	}
	else if (preset.source == Vst3PresetInfo::Source::PresetFile && !preset.location.empty())
	{
		Vst3PresetData data;
		if (Vst3PresetFile::read(QString::fromStdString(preset.location), data)
			&& !data.componentState.empty())
		{
			std::lock_guard<std::mutex> lock(m_rtMutex);
			ok = m_instance->loadState(
				std::span<const uint8_t>(data.componentState.data(), data.componentState.size()),
				std::span<const uint8_t>(data.controllerState.data(), data.controllerState.size()));
		}
	}

	if (ok)
	{
		syncVst3ToModels();
		m_currentPresetName.clear(); // force notification even when re-loading the same preset
		setCurrentPresetName(QString::fromStdString(preset.name));
	}
	return ok;
}

bool Vst3ControlBase::saveUserPreset(const QString& presetName, QString* outPath)
{
	if (!m_instance || !m_instance->isValid() || m_pluginId.isEmpty()) { return false; }
	const QString trimmed = Vst3PresetFile::sanitizeName(presetName.trimmed());
	if (trimmed.isEmpty()) { return false; }

	Vst3PresetData data;
	data.classId = m_pluginId.toUpper().toStdString();
	if (!m_instance->saveState(data.componentState, data.controllerState) || data.componentState.empty())
	{
		return false;
	}

	const QString dirPath = userPresetDirectory();
	if (!QDir().mkpath(dirPath)) { return false; }
	const QString filePath = dirPath + QLatin1Char('/') + trimmed
		+ QLatin1Char('.') + QLatin1String(Vst3PresetFile::Extension);
	if (!Vst3PresetFile::write(filePath, data)) { return false; }

	if (outPath) { *outPath = filePath; }
	m_presetCacheValid = false;
	m_currentPresetName.clear();
	setCurrentPresetName(trimmed);
	return true;
}

} // namespace lmms
