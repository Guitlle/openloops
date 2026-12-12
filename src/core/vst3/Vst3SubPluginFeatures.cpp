/*
 * Vst3SubPluginFeatures.cpp - SubPluginFeatures integration for VST3 plugins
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

#include "Vst3SubPluginFeatures.h"

#include <QLabel>

#include "Engine.h"
#include "Vst3Manager.h"

namespace lmms
{

Vst3SubPluginFeatures::Vst3SubPluginFeatures(Plugin::Type type)
	: SubPluginFeatures(type)
{
}

void Vst3SubPluginFeatures::fillDescriptionWidget(QWidget* parent, const Key* k) const
{
	if (!k) { return; }
	auto* mgr = Engine::getVst3Manager();
	if (!mgr) { return; }

	const Vst3PluginInfo* info = mgr->getPluginInfo(k->attributes["id"].toStdString());
	if (!info) { return; }

	QString title = "<b>" + QString::fromStdString(info->name) + "</b>";
	if (!info->version.empty())
	{
		title += " v" + QString::fromStdString(info->version);
	}
	(new QLabel(parent))->setText(title);

	if (!info->subCategories.empty())
	{
		auto* catLabel = new QLabel(parent);
		catLabel->setText("<i>" + QString::fromStdString(info->subCategories) + "</i>");
		catLabel->setWordWrap(true);
	}
	if (!info->vendor.empty())
	{
		new QLabel(QObject::tr("Vendor: %1").arg(QString::fromStdString(info->vendor)), parent);
	}
	new QLabel(QObject::tr("VST3 CID: %1").arg(QString::fromStdString(info->id)), parent);
	new QLabel(QObject::tr("Bundle: %1").arg(QString::fromStdString(info->bundlePath)), parent);
}

QString Vst3SubPluginFeatures::additionalFileExtensions(const Key&) const
{
	return QString();
}

QString Vst3SubPluginFeatures::displayName(const Key& k) const
{
	if (auto* mgr = Engine::getVst3Manager())
	{
		if (const Vst3PluginInfo* info = mgr->getPluginInfo(k.attributes["id"].toStdString()))
		{
			return QString::fromStdString(info->name);
		}
	}
	return k.name;
}

QString Vst3SubPluginFeatures::description(const Key& k) const
{
	if (auto* mgr = Engine::getVst3Manager())
	{
		if (const Vst3PluginInfo* info = mgr->getPluginInfo(k.attributes["id"].toStdString()))
		{
			QString out;
			if (!info->vendor.empty())
			{
				out += QString::fromStdString(info->vendor);
			}
			if (!info->subCategories.empty())
			{
				if (!out.isEmpty()) { out += " · "; }
				out += QString::fromStdString(info->subCategories);
			}
			if (!out.isEmpty()) { out += "\n"; }
			out += QString::fromStdString(info->id);
			return out.trimmed();
		}
	}
	return QObject::tr("VST3 plugin");
}

const PixmapLoader* Vst3SubPluginFeatures::logo(const Key&) const
{
	return nullptr;
}

void Vst3SubPluginFeatures::listSubPluginKeys(const Plugin::Descriptor* desc, KeyList& kl) const
{
	auto* mgr = Engine::getVst3Manager();
	if (!mgr) { return; }

	for (const auto& [id, info] : mgr->plugins())
	{
		if (info.type == m_type)
		{
			Key::AttributeMap attrs;
			attrs["id"] = QString::fromStdString(id);
			kl.push_back(Key(desc, QString::fromStdString(info.name), attrs));
		}
	}
}

} // namespace lmms
