/*
 * ScriptRunner.h - Subprocess Python runner with trust enforcement, timeout, and 1-step Undo macro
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

#ifndef OPENLOOPS_SCRIPT_RUNNER_H
#define OPENLOOPS_SCRIPT_RUNNER_H

#include <memory>

#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QTemporaryFile>
#include <QTimer>

#include "lmms_export.h"

namespace lmms
{

class ProjectScriptStore;

/**
 * Executes project Python scripts in an isolated QProcess talking to the local
 * OpenLoopsRpcServer, wrapping each run in a single ProjectJournal macro so all
 * mutations revert cleanly with one Ctrl+Z.
 */
class LMMS_EXPORT ScriptRunner : public QObject
{
	Q_OBJECT
public:
	explicit ScriptRunner(ProjectScriptStore* store, QObject* parent = nullptr);
	~ScriptRunner() override;

	bool isRunning() const;
	QString activeScriptId() const { return m_activeScriptId; }
	QString activeScriptName() const { return m_activeScriptName; }

	bool runScript(const QString& scriptId);
	bool runCode(const QString& name, const QString& code, int timeoutMs = 10000, const QString& scriptId = {});
	void stop();

	static QString resolvePythonExecutable();
	static QString resolveSdkPythonPath();

signals:
	void started(const QString& scriptId, const QString& name);
	void outputReceived(const QString& text, bool isError);
	void finished(const QString& scriptId, const QString& name, int exitCode, bool crashed);
	void runningChanged(bool running);

private:
	void closeUndoMacro();
	void cleanupTempFile();

	QPointer<ProjectScriptStore> m_store;
	QProcess* m_process = nullptr;
	QTimer* m_timeoutTimer = nullptr;
	std::unique_ptr<QTemporaryFile> m_tempFile;
	QString m_activeScriptId;
	QString m_activeScriptName;
	bool m_macroOpen = false;
	bool m_timedOut = false;
};

} // namespace lmms

#endif // OPENLOOPS_SCRIPT_RUNNER_H
