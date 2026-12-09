/*
 * ClapSubPluginFeatures.cpp - SubPluginFeatures integration for CLAP plugins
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

#include "ClapSubPluginFeatures.h"

#include <QLabel>

#include "ClapManager.h"
#include "Engine.h"

namespace lmms
{

ClapSubPluginFeatures::ClapSubPluginFeatures(Plugin::Type type)
	: SubPluginFeatures(type)
{
}

void ClapSubPluginFeatures::fillDescriptionWidget(QWidget* parent, const Key* k) const
{
	if (!k) { return; }
	auto* mgr = Engine::getClapManager();
	if (!mgr) { return; }

	const ClapPluginInfo* info = mgr->getPluginInfo(k->attributes["id"].toStdString());
	if (!info) { return; }

	QString title = "<b>" + QString::fromStdString(info->name) + "</b>";
	if (!info->version.empty())
	{
		title += " v" + QString::fromStdString(info->version);
	}
	(new QLabel(parent))->setText(title);

	if (!info->description.empty())
	{
		auto* descLabel = new QLabel(parent);
		descLabel->setText("<i>" + QString::fromStdString(info->description) + "</i>");
		descLabel->setWordWrap(true);
	}
	if (!info->vendor.empty())
	{
		new QLabel(QObject::tr("Vendor: %1").arg(QString::fromStdString(info->vendor)), parent);
	}
	new QLabel(QObject::tr("CLAP ID: %1").arg(QString::fromStdString(info->id)), parent);
	new QLabel(QObject::tr("File: %1").arg(QString::fromStdString(info->libraryPath)), parent);
}

QString ClapSubPluginFeatures::additionalFileExtensions(const Key&) const
{
	return QString();
}

QString ClapSubPluginFeatures::displayName(const Key& k) const
{
	auto* mgr = Engine::getClapManager();
	if (mgr)
	{
		if (const ClapPluginInfo* info = mgr->getPluginInfo(k.attributes["id"].toStdString()))
		{
			return QString::fromStdString(info->name);
		}
	}
	return k.name;
}

QString ClapSubPluginFeatures::description(const Key& k) const
{
	auto* mgr = Engine::getClapManager();
	if (mgr)
	{
		if (const ClapPluginInfo* info = mgr->getPluginInfo(k.attributes["id"].toStdString()))
		{
			QString out;
			if (!info->description.empty())
			{
				out += QString::fromStdString(info->description) + "\n\n";
			}
			out += QString::fromStdString(info->id);
			return out.trimmed();
		}
	}
	return QObject::tr("CLAP plugin");
}

const PixmapLoader* ClapSubPluginFeatures::logo(const Key&) const
{
	return nullptr;
}

void ClapSubPluginFeatures::listSubPluginKeys(const Plugin::Descriptor* desc, KeyList& kl) const
{
	auto* mgr = Engine::getClapManager();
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
