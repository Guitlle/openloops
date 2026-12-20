/*
 * ClapControlBase.h - Shared model/parameter/state bridge for CLAP instruments & effects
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

#ifndef OPENLOOPS_CLAP_CONTROL_BASE_H
#define OPENLOOPS_CLAP_CONTROL_BASE_H

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QString>

#include "AutomatableModel.h"
#include "ClapManager.h"
#include "ClapPluginInstance.h"
#include "lmms_export.h"

namespace lmms
{

class Model;

class LMMS_EXPORT ClapControlBase
{
public:
	struct ParamBinding
	{
		ClapParamInfo info;
		std::unique_ptr<FloatModel> model;
		float lastSentValue = 0.0f;
		double lastSentModAmount = 0.0;
	};

	using LastTweakedCallback = std::function<void(FloatModel*, const QString&)>;
	using PresetChangedCallback = std::function<void(const QString&)>;

	ClapControlBase(Model* ownerModel, const QString& pluginId);
	virtual ~ClapControlBase();

	Model* ownerModel() const { return m_ownerModel; }
	std::shared_ptr<const std::atomic<bool>> aliveToken() const { return m_alive; }

	bool isLoaded() const { return m_instance && m_instance->isValid(); }
	const QString& pluginId() const { return m_pluginId; }
	ClapPluginInstance* clapInstance() { return m_instance.get(); }
	const ClapPluginInstance* clapInstance() const { return m_instance.get(); }

	//! Non-blocking audio-thread guard protecting m_instance and m_params against
	//! concurrent main-thread reload() / teardown. Returns an unlocked lock if a
	//! lifecycle transition is currently in progress.
	std::unique_lock<std::mutex> tryLockAudio() const
	{
		return std::unique_lock<std::mutex>(m_rtMutex, std::try_to_lock);
	}

	const std::vector<ParamBinding>& paramBindings() const { return m_params; }
	size_t controlCount() const { return m_params.size(); }

	//! Returns the most recently tweaked parameter model (from plugin GUI or knob grid),
	//! falling back to the first exposed parameter if none has been tweaked yet.
	FloatModel* lastTweakedModel() const;
	QString lastTweakedParamName() const;
	bool hasLastTweakedParam() const { return m_lastTweakedIndex.has_value(); }
	void setLastTweakedCallback(LastTweakedCallback cb) { m_lastTweakedCb = std::move(cb); }

	//! Native CLAP presets + universal OpenLoops .clapstate user presets
	std::vector<ClapPresetInfo> availablePresets(bool forceRescan = false) const;
	bool loadPreset(const ClapPresetInfo& preset);
	bool saveUserPreset(const QString& presetName, QString* outPath = nullptr);
	const QString& currentPresetName() const { return m_currentPresetName; }
	void setPresetChangedCallback(PresetChangedCallback cb) { m_presetChangedCb = std::move(cb); }

	void reload(double sampleRate, uint32_t framesPerPeriod);
	void reconfigureAudio(double sampleRate, uint32_t framesPerPeriod);
	void syncModelsToClap(f_cnt_t frames = 0);
	void syncClapToModels();
	ClapTransportInfo currentTransport() const;

	void saveClapSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadClapSettings(const QDomElement& parent);

private:
	void buildParamModels();
	void recordLastTweaked(size_t index);

	std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
	Model* m_ownerModel = nullptr;
	QString m_pluginId;
	mutable std::mutex m_rtMutex;
	std::unique_ptr<ClapPluginInstance> m_instance;
	std::vector<ParamBinding> m_params;
	std::unordered_map<clap_id, size_t> m_paramIndexById;
	std::optional<size_t> m_lastTweakedIndex;
	LastTweakedCallback m_lastTweakedCb;
	PresetChangedCallback m_presetChangedCb;
	QString m_currentPresetName;
	bool m_updatingFromPlugin = false;
	std::atomic<bool> m_paramsDirty{true};
	uint32_t m_syncDivider = 0;
	std::vector<size_t> m_dynamicParamIndices;
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_CONTROL_BASE_H
