/*
 * ProjectScriptStore.h - Project-level multi-script storage with XML serialization and trust gate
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

#ifndef OPENLOOPS_PROJECT_SCRIPT_STORE_H
#define OPENLOOPS_PROJECT_SCRIPT_STORE_H

#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QObject>
#include <QString>

#include "lmms_export.h"

namespace lmms
{

enum class ScriptRole : int
{
	Setup = 0,
	LivePattern = 1,
	Macro = 2,
	Utility = 3
};

struct ProjectScript
{
	QString id;
	QString name;
	QString code;
	ScriptRole role = ScriptRole::LivePattern;
	bool pinned = false;
	int timeoutMs = 10000;
};

struct ScriptTemplate
{
	QString category;
	QString name;
	QString description;
	ScriptRole role = ScriptRole::LivePattern;
	bool pinned = false;
	QString code;
};

/**
 * Stores named Python scripts inside a Song project (.mmpz XML) and enforces a
 * project trust gate so scripts loaded from external files cannot execute until
 * the user explicitly trusts the project.
 */
class LMMS_EXPORT ProjectScriptStore : public QObject
{
	Q_OBJECT
public:
	explicit ProjectScriptStore(QObject* parent = nullptr);
	~ProjectScriptStore() override = default;

	const std::vector<ProjectScript>& scripts() const { return m_scripts; }
	int count() const { return static_cast<int>(m_scripts.size()); }
	bool empty() const { return m_scripts.empty(); }

	const ProjectScript* findById(const QString& id) const;
	const ProjectScript* findByName(const QString& name) const;

	QString addScript(const ProjectScript& script);
	bool updateScript(const ProjectScript& script);
	bool removeScript(const QString& id);
	QString duplicateScript(const QString& id);
	void clear();

	//! Trust gate: new/empty projects start trusted; loading >=1 script from XML
	//! marks the project untrusted until the user explicitly approves execution.
	bool isTrusted() const { return m_trusted; }
	void setTrusted(bool trusted);

	//! SHA-256 hex digest of all script names/roles/code in order.
	QString scriptsFingerprint() const;

	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& scriptsElem);

	static QString roleToString(ScriptRole role);
	static ScriptRole roleFromString(const QString& str);
	static QString roleBadge(ScriptRole role);
	static QString roleDisplayName(ScriptRole role);
	static QString defaultStarterCode(ScriptRole role);
	static const std::vector<ScriptTemplate>& builtinTemplates();

signals:
	void scriptsChanged();
	void trustChanged(bool trusted);

private:
	std::vector<ProjectScript> m_scripts;
	bool m_trusted = true;
};

} // namespace lmms

#endif // OPENLOOPS_PROJECT_SCRIPT_STORE_H
