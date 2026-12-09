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

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QString>

#include "AutomatableModel.h"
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
	};

	ClapControlBase(Model* ownerModel, const QString& pluginId);
	virtual ~ClapControlBase();

	bool isLoaded() const { return m_instance && m_instance->isValid(); }
	const QString& pluginId() const { return m_pluginId; }
	ClapPluginInstance* clapInstance() { return m_instance.get(); }
	const ClapPluginInstance* clapInstance() const { return m_instance.get(); }

	const std::vector<ParamBinding>& paramBindings() const { return m_params; }
	size_t controlCount() const { return m_params.size(); }

	void reload(double sampleRate, uint32_t framesPerPeriod);
	void syncModelsToClap(f_cnt_t frames = 0);
	void syncClapToModels();
	ClapTransportInfo currentTransport() const;

	void saveClapSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadClapSettings(const QDomElement& parent);

private:
	void buildParamModels();

	Model* m_ownerModel = nullptr;
	QString m_pluginId;
	std::unique_ptr<ClapPluginInstance> m_instance;
	std::vector<ParamBinding> m_params;
	std::unordered_map<clap_id, size_t> m_paramIndexById;
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_CONTROL_BASE_H
