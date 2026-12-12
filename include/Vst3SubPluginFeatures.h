/*
 * Vst3SubPluginFeatures.h - SubPluginFeatures integration for VST3 plugins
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

#ifndef OPENLOOPS_VST3_SUB_PLUGIN_FEATURES_H
#define OPENLOOPS_VST3_SUB_PLUGIN_FEATURES_H

#include "Plugin.h"
#include "lmms_export.h"

namespace lmms
{

class LMMS_EXPORT Vst3SubPluginFeatures : public Plugin::Descriptor::SubPluginFeatures
{
public:
	explicit Vst3SubPluginFeatures(Plugin::Type type);

	void fillDescriptionWidget(QWidget* parent, const Key* k) const override;
	QString additionalFileExtensions(const Key& k) const override;
	QString displayName(const Key& k) const override;
	QString description(const Key& k) const override;
	const PixmapLoader* logo(const Key& k) const override;
	void listSubPluginKeys(const Plugin::Descriptor* desc, KeyList& kl) const override;
};

} // namespace lmms

#endif // OPENLOOPS_VST3_SUB_PLUGIN_FEATURES_H
