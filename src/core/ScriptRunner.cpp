/*
 * ScriptRunner.cpp - Subprocess Python runner with trust enforcement, timeout, and 1-step Undo macro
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

#include "ScriptRunner.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QStandardPaths>

#include "Engine.h"
#include "OpenLoopsRpcServer.h"
#include "ProjectJournal.h"
#include "ProjectScriptStore.h"

namespace lmms
{

ScriptRunner::ScriptRunner(ProjectScriptStore* store, QObject* parent)
	: QObject(parent)
	, m_store(store)
{
	m_process = new QProcess(this);
	m_timeoutTimer = new QTimer(this);
	m_timeoutTimer->setSingleShot(true);

	connect(m_process, &QProcess::readyReadStandardOutput, this, [this]() {
		const QByteArray bytes = m_process->readAllStandardOutput();
		if (!bytes.isEmpty())
		{
			emit outputReceived(QString::fromUtf8(bytes), false);
		}
	});

	connect(m_process, &QProcess::readyReadStandardError, this, [this]() {
		const QByteArray bytes = m_process->readAllStandardError();
		if (!bytes.isEmpty())
		{
			emit outputReceived(QString::fromUtf8(bytes), true);
		}
	});

	connect(m_process, &QProcess::finished, this,
		[this](int exitCode, QProcess::ExitStatus exitStatus) {
			m_timeoutTimer->stop();
			closeUndoMacro();
			cleanupTempFile();

			const QString id = m_activeScriptId;
			const QString name = m_activeScriptName;
			const bool crashed = (exitStatus == QProcess::CrashExit) || m_timedOut;
			m_activeScriptId.clear();
			m_activeScriptName.clear();
			m_timedOut = false;

			emit runningChanged(false);
			emit finished(id, name, exitCode, crashed);
		});

	connect(m_process, &QProcess::errorOccurred, this,
		[this](QProcess::ProcessError err) {
			if (err == QProcess::FailedToStart)
			{
				m_timeoutTimer->stop();
				closeUndoMacro();
				cleanupTempFile();

				const QString id = m_activeScriptId;
				const QString name = m_activeScriptName;
				m_activeScriptId.clear();
				m_activeScriptName.clear();

				emit outputReceived(
					tr("Failed to start Python executable: %1\n").arg(m_process->program()), true);
				emit runningChanged(false);
				emit finished(id, name, -1, true);
			}
		});

	connect(m_timeoutTimer, &QTimer::timeout, this, [this]() {
		if (isRunning())
		{
			m_timedOut = true;
			emit outputReceived(tr("\n[Script timed out — terminating subprocess]\n"), true);
			stop();
		}
	});
}

ScriptRunner::~ScriptRunner()
{
	if (isRunning())
	{
		m_process->kill();
		m_process->waitForFinished(500);
	}
	closeUndoMacro();
	cleanupTempFile();
}

bool ScriptRunner::isRunning() const
{
	return m_process && m_process->state() != QProcess::NotRunning;
}

bool ScriptRunner::runScript(const QString& scriptId)
{
	if (!m_store)
	{
		emit outputReceived(tr("No project script store available.\n"), true);
		return false;
	}
	const ProjectScript* s = m_store->findById(scriptId);
	if (!s)
	{
		emit outputReceived(tr("Script not found.\n"), true);
		return false;
	}
	return runCode(s->name, s->code, s->timeoutMs, s->id);
}

bool ScriptRunner::runCode(const QString& name, const QString& code, int timeoutMs, const QString& scriptId)
{
	if (m_store && !m_store->isTrusted())
	{
		emit outputReceived(
			tr("Blocked: project scripts are untrusted. Review the scripts and click 'Trust Project Scripts' first.\n"),
			true);
		return false;
	}

	if (isRunning())
	{
		emit outputReceived(
			tr("Another script ('%1') is already running. Stop it first.\n").arg(m_activeScriptName),
			true);
		return false;
	}

	const QString pythonExe = resolvePythonExecutable();
	if (pythonExe.isEmpty())
	{
		emit outputReceived(
			tr("Could not locate a Python 3 interpreter. Set OPENLOOPS_PYTHON or install python3.\n"),
			true);
		return false;
	}

	m_tempFile = std::make_unique<QTemporaryFile>(QDir::tempPath() + QStringLiteral("/openloops_script_XXXXXX.py"));
	m_tempFile->setAutoRemove(true);
	if (!m_tempFile->open())
	{
		emit outputReceived(tr("Failed to create temporary script file.\n"), true);
		m_tempFile.reset();
		return false;
	}
	m_tempFile->write(code.toUtf8());
	m_tempFile->flush();
	const QString scriptPath = m_tempFile->fileName();
	m_tempFile->close();

	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	QString socketPath = OpenLoopsRpcServer::defaultSocketName();
	if (auto* rpc = Engine::getRpcServer(); rpc && !rpc->fullServerName().isEmpty())
	{
		socketPath = rpc->fullServerName();
	}
	env.insert(QStringLiteral("OPENLOOPS_RPC_SOCKET"), socketPath);
	env.insert(QStringLiteral("OPENLOOPS_SCRIPT_NAME"), name);
	env.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));

	const QString sdkPath = resolveSdkPythonPath();
	if (!sdkPath.isEmpty())
	{
		const QString existing = env.value(QStringLiteral("PYTHONPATH"));
		env.insert(QStringLiteral("PYTHONPATH"),
			existing.isEmpty() ? sdkPath : (sdkPath + QDir::listSeparator() + existing));
	}

	m_process->setProcessEnvironment(env);

	// Wrap all RPC mutations made by this script run into a single 1-step Undo entry.
	if (auto* journal = Engine::projectJournal())
	{
		journal->beginMacro(QStringLiteral("Script: %1").arg(name), QStringLiteral("Script"));
		m_macroOpen = true;
	}

	m_activeScriptId = scriptId;
	m_activeScriptName = name;
	m_timedOut = false;

	if (timeoutMs > 0)
	{
		m_timeoutTimer->start(timeoutMs);
	}

	m_process->start(pythonExe, {QStringLiteral("-u"), scriptPath});
	emit runningChanged(true);
	emit started(scriptId, name);
	return true;
}

void ScriptRunner::stop()
{
	m_timeoutTimer->stop();
	if (!isRunning())
	{
		closeUndoMacro();
		cleanupTempFile();
		return;
	}

	m_process->terminate();
	QPointer<QProcess> proc(m_process);
	QTimer::singleShot(500, this, [proc]() {
		if (proc && proc->state() != QProcess::NotRunning)
		{
			proc->kill();
		}
	});
}

void ScriptRunner::closeUndoMacro()
{
	if (!m_macroOpen) { return; }
	m_macroOpen = false;
	if (auto* journal = Engine::projectJournal())
	{
		journal->endMacro();
	}
}

void ScriptRunner::cleanupTempFile()
{
	m_tempFile.reset();
}

QString ScriptRunner::resolvePythonExecutable()
{
	const QString envPy = qEnvironmentVariable("OPENLOOPS_PYTHON").trimmed();
	if (!envPy.isEmpty() && QFileInfo::exists(envPy))
	{
		return envPy;
	}

	const QString appDir = QCoreApplication::applicationDirPath();
	const QStringList localCandidates = {
		QDir(appDir).filePath(QStringLiteral("../.venv/bin/python3")),
		QDir(appDir).filePath(QStringLiteral("../venv/bin/python3")),
		QDir::current().filePath(QStringLiteral(".venv/bin/python3")),
		QDir::current().filePath(QStringLiteral("venv/bin/python3")),
	};
	for (const QString& cand : localCandidates)
	{
		const QFileInfo fi(cand);
		if (fi.exists() && fi.isExecutable())
		{
			return fi.absoluteFilePath();
		}
	}

	if (const QString p3 = QStandardPaths::findExecutable(QStringLiteral("python3")); !p3.isEmpty())
	{
		return p3;
	}
	return QStandardPaths::findExecutable(QStringLiteral("python"));
}

QString ScriptRunner::resolveSdkPythonPath()
{
	const QString appDir = QCoreApplication::applicationDirPath();
	const QStringList candidates = {
		QDir(appDir).filePath(QStringLiteral("python")),
		QDir(appDir).filePath(QStringLiteral("../python")),
		QDir(appDir).filePath(QStringLiteral("../share/openloops/python")),
		QDir::current().filePath(QStringLiteral("python")),
	};
	for (const QString& cand : candidates)
	{
		const QFileInfo fi(cand);
		if (fi.exists() && fi.isDir() && QFileInfo::exists(QDir(cand).filePath(QStringLiteral("openloops.py"))))
		{
			return fi.absoluteFilePath();
		}
	}
	return {};
}

} // namespace lmms
