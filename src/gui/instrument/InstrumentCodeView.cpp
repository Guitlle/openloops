/*
 * InstrumentCodeView.cpp - Safe text/code parameter editor tab for any Instrument
 *
 * Copyright (c) 2026 OpenLoops Studio
 */

#include "InstrumentCodeView.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <vector>

#include "AutomatableModel.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "ParamPath.h"

namespace lmms::gui
{

InstrumentCodeView::InstrumentCodeView(InstrumentTrack* track, QWidget* parent)
	: QWidget(parent)
	, m_track(track)
{
	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(5);

	// Top bar: Scope selector + Search filter + Action buttons
	auto* topRow = new QHBoxLayout();
	topRow->setSpacing(4);

	m_scopeCombo = new QComboBox(this);
	m_scopeCombo->addItem(tr("All Params"), 0);
	m_scopeCombo->addItem(tr("Modified"), 1);
	m_scopeCombo->addItem(tr("Spectral / Adv"), 2);
	m_scopeCombo->setFixedWidth(104);
	m_scopeCombo->setToolTip(tr("Choose which instrument parameters to list"));
	topRow->addWidget(m_scopeCombo);

	m_filterEdit = new QLineEdit(this);
	m_filterEdit->setPlaceholderText(tr("Filter (e.g. spec, filter, lfo)..."));
	m_filterEdit->setClearButtonEnabled(true);
	topRow->addWidget(m_filterEdit, 1);

	m_applyBtn = new QPushButton(tr("Apply"), this);
	m_applyBtn->setToolTip(tr("Validate and apply config (Ctrl+Enter)"));
	m_applyBtn->setFixedHeight(22);
	topRow->addWidget(m_applyBtn);

	m_refreshBtn = new QPushButton(tr("Sync"), this);
	m_refreshBtn->setToolTip(tr("Reload current parameter values from instrument"));
	m_refreshBtn->setFixedHeight(22);
	topRow->addWidget(m_refreshBtn);

	m_copyBtn = new QPushButton(tr("Copy"), this);
	m_copyBtn->setToolTip(tr("Copy current config text to clipboard"));
	m_copyBtn->setFixedHeight(22);
	topRow->addWidget(m_copyBtn);

	m_resetBtn = new QPushButton(tr("Reset"), this);
	m_resetBtn->setToolTip(tr("Reset all listed parameters to their default values"));
	m_resetBtn->setFixedHeight(22);
	topRow->addWidget(m_resetBtn);

	root->addLayout(topRow);

	// Monospace code editor
	m_editor = new QPlainTextEdit(this);
	QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	mono.setPointSize(9);
	m_editor->setFont(mono);
	m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
	m_editor->setPlaceholderText(tr("# key = value (Ctrl+Enter to apply)\n# Values are safely clamped to each parameter's valid range."));
	m_editor->setStyleSheet(QStringLiteral(
		"QPlainTextEdit { background: #12151b; color: #dbe7f5; border: 1px solid #2b3240; border-radius: 4px; padding: 4px; }"));
	m_editor->installEventFilter(this);
	root->addWidget(m_editor, 1);

	// Status bar
	m_statusLabel = new QLabel(tr("Ready — edit key = value pairs and press Ctrl+Enter to apply."), this);
	m_statusLabel->setStyleSheet(QStringLiteral("QLabel { color: #8c99ad; font-size: 10px; }"));
	m_statusLabel->setWordWrap(true);
	root->addWidget(m_statusLabel);

	connect(m_scopeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &InstrumentCodeView::onFilterChanged);
	connect(m_filterEdit, &QLineEdit::textChanged, this, &InstrumentCodeView::onFilterChanged);
	connect(m_applyBtn, &QPushButton::clicked, this, &InstrumentCodeView::onApplyClicked);
	connect(m_refreshBtn, &QPushButton::clicked, this, &InstrumentCodeView::onRefreshClicked);
	connect(m_copyBtn, &QPushButton::clicked, this, &InstrumentCodeView::onCopyClicked);
	connect(m_resetBtn, &QPushButton::clicked, this, &InstrumentCodeView::onResetClicked);

	refreshFromInstrument();
}

void InstrumentCodeView::setTrack(InstrumentTrack* track)
{
	m_track = track;
	refreshFromInstrument();
}

void InstrumentCodeView::showEvent(QShowEvent* event)
{
	QWidget::showEvent(event);
	refreshFromInstrument();
}

bool InstrumentCodeView::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_editor && event->type() == QEvent::KeyPress)
	{
		auto* ke = static_cast<QKeyEvent*>(event);
		if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
			&& (ke->modifiers() & Qt::ControlModifier))
		{
			onApplyClicked();
			return true;
		}
	}
	return QWidget::eventFilter(watched, event);
}

QMap<QString, AutomatableModel*> InstrumentCodeView::collectInstrumentModels() const
{
	QMap<QString, AutomatableModel*> out;
	if (!m_track || !m_track->instrument()) { return out; }

	Instrument* inst = m_track->instrument();
	ParamPath::ensurePluginKeysDiscovered(inst);
	const auto children = inst->findChildren<AutomatableModel*>();
	for (AutomatableModel* m : children)
	{
		if (!m) { continue; }
		const QString key = m->paramKey();
		if (key.isEmpty()) { continue; }
		if (!out.contains(key))
		{
			out.insert(key, m);
		}
	}
	return out;
}

QString InstrumentCodeView::formatValueForModel(const AutomatableModel* model, float val)
{
	if (!model) { return QString::number(val, 'f', 3); }
	if (qobject_cast<const BoolModel*>(model) != nullptr)
	{
		return (val >= 0.5f) ? QStringLiteral("1") : QStringLiteral("0");
	}
	if (qobject_cast<const IntModel*>(model) != nullptr)
	{
		return QString::number(static_cast<int>(std::lround(val)));
	}
	QString s = QString::number(val, 'f', 4);
	while (s.contains(QLatin1Char('.')) && (s.endsWith(QLatin1Char('0')) || s.endsWith(QLatin1Char('.'))))
	{
		const bool dot = s.endsWith(QLatin1Char('.'));
		s.chop(1);
		if (dot) { break; }
	}
	return s;
}

QString InstrumentCodeView::formatRangeHint(const AutomatableModel* model)
{
	if (!model) { return QString(); }
	if (qobject_cast<const BoolModel*>(model) != nullptr)
	{
		return QStringLiteral("0 | 1");
	}
	if (qobject_cast<const IntModel*>(model) != nullptr)
	{
		return QStringLiteral("%1..%2")
			.arg(static_cast<int>(std::lround(model->minValue<float>())))
			.arg(static_cast<int>(std::lround(model->maxValue<float>())));
	}
	return QStringLiteral("%1..%2")
		.arg(formatValueForModel(model, model->minValue<float>()))
		.arg(formatValueForModel(model, model->maxValue<float>()));
}

QString InstrumentCodeView::exportConfigText(int filterMode, const QString& searchFilter) const
{
	const auto models = collectInstrumentModels();
	if (models.isEmpty())
	{
		return tr("# No named AutomatableModel parameters found on this instrument.\n");
	}

	const QString needle = searchFilter.trimmed().toLower();
	QStringList lines;
	const QString instName = (m_track && m_track->instrument())
		? m_track->instrument()->displayName()
		: tr("Instrument");
	lines << QStringLiteral("# %1 — key = value (Ctrl+Enter to apply)").arg(instName);

	int shown = 0;
	for (auto it = models.cbegin(); it != models.cend(); ++it)
	{
		const QString& key = it.key();
		AutomatableModel* m = it.value();
		if (!m) { continue; }

		if (filterMode == 1) // Modified only
		{
			if (std::abs(m->value<float>() - m->initValue<float>()) < 1e-4f) { continue; }
		}
		else if (filterMode == 2) // Spectral / Advanced
		{
			if (!key.contains(QLatin1String("spec_"), Qt::CaseInsensitive)
				&& !key.contains(QLatin1String("gran_"), Qt::CaseInsensitive)
				&& !key.contains(QLatin1String("macro_"), Qt::CaseInsensitive))
			{
				continue;
			}
		}

		if (!needle.isEmpty() && !key.toLower().contains(needle))
		{
			continue;
		}

		const QString valStr = formatValueForModel(m, m->value<float>());
		const QString rangeStr = formatRangeHint(m);
		const QString paddedKey = key.leftJustified(22, QLatin1Char(' '));
		lines << QStringLiteral("%1 = %2   # %3").arg(paddedKey, valStr.leftJustified(8, QLatin1Char(' ')), rangeStr);
		++shown;
	}

	if (shown == 0)
	{
		lines << tr("# (No parameters match the current filter)");
	}
	return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

void InstrumentCodeView::refreshFromInstrument()
{
	if (!m_editor) { return; }
	const int mode = m_scopeCombo ? m_scopeCombo->currentData().toInt() : 0;
	const QString filter = m_filterEdit ? m_filterEdit->text() : QString();
	m_editor->setPlainText(exportConfigText(mode, filter));
	const auto models = collectInstrumentModels();
	setStatus(tr("Synced %1 parameters — Ctrl+Enter to apply.").arg(models.size()), false);
}

bool InstrumentCodeView::applyConfigText(const QString& text, QString* outMessage, int* outChangedCount)
{
	if (outChangedCount) { *outChangedCount = 0; }
	const auto models = collectInstrumentModels();
	if (models.isEmpty())
	{
		if (outMessage) { *outMessage = tr("No active instrument with named parameters."); }
		return false;
	}

	struct PendingEdit
	{
		AutomatableModel* model = nullptr;
		float value = 0.0f;
		bool clamped = false;
	};
	std::vector<PendingEdit> edits;
	int clampedCount = 0;

	const QStringList lines = text.split(QLatin1Char('\n'));
	for (int idx = 0; idx < lines.size(); ++idx)
	{
		QString line = lines[idx];
		const int hashPos = line.indexOf(QLatin1Char('#'));
		if (hashPos >= 0) { line = line.left(hashPos); }
		const int slashPos = line.indexOf(QLatin1String("//"));
		if (slashPos >= 0) { line = line.left(slashPos); }
		line = line.trimmed();
		if (line.isEmpty()) { continue; }

		const int eqPos = line.indexOf(QLatin1Char('='));
		if (eqPos <= 0)
		{
			if (outMessage) { *outMessage = tr("Line %1: expected 'key = value'.").arg(idx + 1); }
			return false;
		}

		const QString key = line.left(eqPos).trimmed();
		const QString rawVal = line.mid(eqPos + 1).trimmed();
		if (key.isEmpty() || rawVal.isEmpty())
		{
			if (outMessage) { *outMessage = tr("Line %1: missing key or value.").arg(idx + 1); }
			return false;
		}

		auto it = models.find(key);
		if (it == models.end() || !it.value())
		{
			if (outMessage) { *outMessage = tr("Line %1: unknown parameter '%2'.").arg(idx + 1).arg(key); }
			return false;
		}

		AutomatableModel* m = it.value();
		float parsed = 0.0f;
		const QString lowVal = rawVal.toLower();
		if (lowVal == QLatin1String("true") || lowVal == QLatin1String("on") || lowVal == QLatin1String("yes"))
		{
			parsed = 1.0f;
		}
		else if (lowVal == QLatin1String("false") || lowVal == QLatin1String("off") || lowVal == QLatin1String("no"))
		{
			parsed = 0.0f;
		}
		else
		{
			bool ok = false;
			parsed = rawVal.toFloat(&ok);
			if (!ok || !std::isfinite(parsed))
			{
				if (outMessage)
				{
					*outMessage = tr("Line %1: invalid number '%2' for '%3'.").arg(idx + 1).arg(rawVal, key);
				}
				return false;
			}
		}

		const float minV = m->minValue<float>();
		const float maxV = m->maxValue<float>();
		const float clamped = std::clamp(parsed, minV, maxV);
		const bool wasClamped = std::abs(clamped - parsed) > 1e-5f;
		if (wasClamped) { ++clampedCount; }

		edits.push_back(PendingEdit{ m, clamped, wasClamped });
	}

	// Atomic apply: only mutate models once every line validated cleanly
	int changed = 0;
	for (const auto& e : edits)
	{
		if (std::abs(e.model->value<float>() - e.value) > 1e-5f)
		{
			e.model->setValue(e.value);
			++changed;
		}
	}

	if (outChangedCount) { *outChangedCount = changed; }
	if (outMessage)
	{
		if (clampedCount > 0)
		{
			*outMessage = tr("Applied %1 change(s) (%2 clamped to safe range).").arg(changed).arg(clampedCount);
		}
		else
		{
			*outMessage = tr("Applied %1 change(s).").arg(changed);
		}
	}
	return true;
}

void InstrumentCodeView::setStatus(const QString& msg, bool isError)
{
	if (!m_statusLabel) { return; }
	m_statusLabel->setText(msg);
	m_statusLabel->setStyleSheet(isError
		? QStringLiteral("QLabel { color: #f87171; font-size: 10px; font-weight: 600; }")
		: QStringLiteral("QLabel { color: #6ee7b7; font-size: 10px; }"));
}

void InstrumentCodeView::onApplyClicked()
{
	if (!m_editor) { return; }
	QString msg;
	int changed = 0;
	if (applyConfigText(m_editor->toPlainText(), &msg, &changed))
	{
		setStatus(msg, false);
	}
	else
	{
		setStatus(msg, true);
	}
}

void InstrumentCodeView::onRefreshClicked()
{
	refreshFromInstrument();
}

void InstrumentCodeView::onCopyClicked()
{
	if (!m_editor) { return; }
	if (auto* cb = QApplication::clipboard())
	{
		cb->setText(m_editor->toPlainText());
		setStatus(tr("Copied config to clipboard."), false);
	}
}

void InstrumentCodeView::onResetClicked()
{
	const auto models = collectInstrumentModels();
	const int mode = m_scopeCombo ? m_scopeCombo->currentData().toInt() : 0;
	const QString needle = m_filterEdit ? m_filterEdit->text().trimmed().toLower() : QString();
	int resetCount = 0;
	for (auto it = models.cbegin(); it != models.cend(); ++it)
	{
		const QString& key = it.key();
		AutomatableModel* m = it.value();
		if (!m) { continue; }
		if (mode == 2
			&& !key.contains(QLatin1String("spec_"), Qt::CaseInsensitive)
			&& !key.contains(QLatin1String("gran_"), Qt::CaseInsensitive)
			&& !key.contains(QLatin1String("macro_"), Qt::CaseInsensitive))
		{
			continue;
		}
		if (!needle.isEmpty() && !key.toLower().contains(needle)) { continue; }
		if (std::abs(m->value<float>() - m->initValue<float>()) > 1e-5f)
		{
			m->reset();
			++resetCount;
		}
	}
	refreshFromInstrument();
	setStatus(tr("Reset %1 parameter(s) to default.").arg(resetCount), false);
}

void InstrumentCodeView::onFilterChanged()
{
	refreshFromInstrument();
}

} // namespace lmms::gui
