/*
 * InstrumentCodeView.h - Safe text/code parameter editor tab for any Instrument
 *
 * Copyright (c) 2026 OpenLoops Studio
 */

#ifndef LMMS_GUI_INSTRUMENT_CODE_VIEW_H
#define LMMS_GUI_INSTRUMENT_CODE_VIEW_H

#include <QMap>
#include <QPointer>
#include <QString>
#include <QWidget>

#include "lmms_export.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace lmms
{

class AutomatableModel;
class InstrumentTrack;

namespace gui
{

class LMMS_EXPORT InstrumentCodeView : public QWidget
{
	Q_OBJECT

public:
	explicit InstrumentCodeView(InstrumentTrack* track, QWidget* parent = nullptr);

	void setTrack(InstrumentTrack* track);
	void refreshFromInstrument();

	// Pure, atomic text config parser & applier (safe for tests and live edits).
	// Validates every line before mutating any model; rejects unknown keys / NaN / garbage.
	bool applyConfigText(const QString& text, QString* outMessage = nullptr, int* outChangedCount = nullptr);
	QString exportConfigText(int filterMode = 0, const QString& searchFilter = QString()) const;

protected:
	void showEvent(QShowEvent* event) override;
	bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
	void onApplyClicked();
	void onRefreshClicked();
	void onCopyClicked();
	void onResetClicked();
	void onFilterChanged();

private:
	QMap<QString, AutomatableModel*> collectInstrumentModels() const;
	static QString formatValueForModel(const AutomatableModel* model, float val);
	static QString formatRangeHint(const AutomatableModel* model);
	void setStatus(const QString& msg, bool isError);

	QPointer<InstrumentTrack> m_track;
	QComboBox* m_scopeCombo = nullptr;
	QLineEdit* m_filterEdit = nullptr;
	QPlainTextEdit* m_editor = nullptr;
	QLabel* m_statusLabel = nullptr;
	QPushButton* m_applyBtn = nullptr;
	QPushButton* m_refreshBtn = nullptr;
	QPushButton* m_copyBtn = nullptr;
	QPushButton* m_resetBtn = nullptr;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_GUI_INSTRUMENT_CODE_VIEW_H
