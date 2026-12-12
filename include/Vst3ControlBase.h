/*
 * Vst3ControlBase.h - Shared model/parameter/state bridge for VST3 instruments & effects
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

#ifndef OPENLOOPS_VST3_CONTROL_BASE_H
#define OPENLOOPS_VST3_CONTROL_BASE_H

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QString>

#include "AutomatableModel.h"
#include "Vst3PluginInstance.h"
#include "lmms_export.h"

namespace lmms
{

class Model;

class LMMS_EXPORT Vst3ControlBase
{
public:
	struct ParamBinding
	{
		Vst3ParamInfo info;
		std::unique_ptr<FloatModel> model;
		float lastSentValue = 0.0f;
	};

	using LastTweakedCallback = std::function<void(FloatModel*, const QString&)>;

	Vst3ControlBase(Model* ownerModel, const QString& pluginId);
	virtual ~Vst3ControlBase();

	Model* ownerModel() const { return m_ownerModel; }
	std::shared_ptr<const std::atomic<bool>> aliveToken() const { return m_alive; }

	bool isLoaded() const { return m_instance && m_instance->isValid(); }
	const QString& pluginId() const { return m_pluginId; }
	Vst3PluginInstance* vst3Instance() { return m_instance.get(); }
	const Vst3PluginInstance* vst3Instance() const { return m_instance.get(); }

	//! Non-blocking audio-thread guard protecting m_instance and m_params against
	//! concurrent main-thread reload() / teardown.
	std::unique_lock<std::mutex> tryLockAudio() const
	{
		return std::unique_lock<std::mutex>(m_rtMutex, std::try_to_lock);
	}

	const std::vector<ParamBinding>& paramBindings() const { return m_params; }
	size_t controlCount() const { return m_params.size(); }

	FloatModel* lastTweakedModel() const;
	QString lastTweakedParamName() const;
	bool hasLastTweakedParam() const { return m_lastTweakedIndex.has_value(); }
	void setLastTweakedCallback(LastTweakedCallback cb) { m_lastTweakedCb = std::move(cb); }

	void reload(double sampleRate, uint32_t framesPerPeriod);
	void reconfigureAudio(double sampleRate, uint32_t framesPerPeriod);
	void syncModelsToVst3(f_cnt_t frames = 0);
	void syncVst3ToModels();
	Vst3TransportInfo currentTransport() const;

	void saveVst3Settings(QDomDocument& doc, QDomElement& parent) const;
	void loadVst3Settings(const QDomElement& parent);

private:
	void buildParamModels();
	void recordLastTweaked(size_t index);

	std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
	Model* m_ownerModel = nullptr;
	QString m_pluginId;
	mutable std::mutex m_rtMutex;
	std::unique_ptr<Vst3PluginInstance> m_instance;
	std::vector<ParamBinding> m_params;
	std::unordered_map<Steinberg::Vst::ParamID, size_t> m_paramIndexById;
	std::optional<size_t> m_lastTweakedIndex;
	LastTweakedCallback m_lastTweakedCb;
	bool m_updatingFromPlugin = false;
};

} // namespace lmms

#endif // OPENLOOPS_VST3_CONTROL_BASE_H
