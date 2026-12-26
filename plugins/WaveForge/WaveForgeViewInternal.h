/*
 * WaveForgeViewInternal.h - Shared internal Qt includes and inline UI helpers for WaveForge views
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#ifndef OPENLOOPS_WAVEFORGE_VIEW_INTERNAL_H
#define OPENLOOPS_WAVEFORGE_VIEW_INTERNAL_H

#include "WaveForgeView.h"

#include <algorithm>
#include <cmath>

#include <QAction>
#include <QComboBox>
#include <QToolButton>
#include "StudioHelp.h"
#include "UiAnimationClock.h"
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "Knob.h"
#include "StringPairDrag.h"

namespace lmms::gui::waveforge_detail
{

constexpr int kWaveForgeUiWidth = 840;
constexpr int kWaveForgeUiHeight = 478;

class NoWheelComboFilter final : public QObject
{
public:
	using QObject::QObject;
	bool eventFilter(QObject* obj, QEvent* ev) override
	{
		if (ev && ev->type() == QEvent::Wheel)
		{
			ev->ignore();
			return true;
		}
		return QObject::eventFilter(obj, ev);
	}
};

inline void configureComboNoScroll(QComboBox* cb)
{
	if (!cb) { return; }
	cb->setFocusPolicy(Qt::StrongFocus);
	cb->installEventFilter(new NoWheelComboFilter(cb));
}

inline Knob* makeKnob(QWidget* parent, QHBoxLayout* row, FloatModel& model, const QString& label, const QString& unit)
{
	auto* k = new Knob(KnobType::Bright26, label, parent);
	k->setModel(&model);
	if (!model.paramKey().isEmpty())
	{
		k->setProperty("_ol_param_key", model.paramKey());
	}
	k->setHintText(label + QStringLiteral(":"), unit);
	row->addWidget(k);
	return k;
}

inline bool isSupportedAudioDrop(const QMimeData* mime, QString& outPath)
{
	if (!mime || !mime->hasUrls()) { return false; }
	for (const QUrl& url : mime->urls())
	{
		if (!url.isLocalFile()) { continue; }
		const QString local = url.toLocalFile();
		const QString ext = QFileInfo(local).suffix().toLower();
		if (ext == QLatin1String("wav") || ext == QLatin1String("flac")
			|| ext == QLatin1String("ogg") || ext == QLatin1String("mp3"))
		{
			outPath = local;
			return true;
		}
	}
	return false;
}

inline QStringList modSourceNames()
{
	return {
		QStringLiteral("Off"),
		QStringLiteral("Env 1"),
		QStringLiteral("Env 2"),
		QStringLiteral("Env 3"),
		QStringLiteral("LFO 1"),
		QStringLiteral("LFO 2"),
		QStringLiteral("Vel"),
		QStringLiteral("Key"),
		QStringLiteral("ModWh"),
		QStringLiteral("AT"),
		QStringLiteral("Mac 1"),
		QStringLiteral("Mac 2"),
		QStringLiteral("Mac 3"),
		QStringLiteral("Mac 4"),
		QStringLiteral("MW×LFO1"),
		QStringLiteral("AT×LFO1")
	};
}

inline QStringList modDestNames()
{
	return {
		QStringLiteral("Off"),
		QStringLiteral("A Pos"),
		QStringLiteral("B Pos"),
		QStringLiteral("A Warp"),
		QStringLiteral("B Warp"),
		QStringLiteral("Pitch"),
		QStringLiteral("A Ptch"),
		QStringLiteral("B Ptch"),
		QStringLiteral("Cutoff"),
		QStringLiteral("Res"),
		QStringLiteral("Drive"),
		QStringLiteral("Detune"),
		QStringLiteral("Mrph X"),
		QStringLiteral("Mrph Y"),
		QStringLiteral("Pan"),
		QStringLiteral("Level"),
		QStringLiteral("Noise"),
		QStringLiteral("Sub"),
		QStringLiteral("LFO1 R"),
		QStringLiteral("LFO2 R")
	};
}

inline QStringList lfoShapeNames()
{
	return {
		QStringLiteral("Sine"),
		QStringLiteral("Tri"),
		QStringLiteral("Saw ↑"),
		QStringLiteral("Saw ↓"),
		QStringLiteral("Square"),
		QStringLiteral("S&H")
	};
}

inline QStringList lfoSyncRateNames()
{
	return {
		QStringLiteral("1/1"),
		QStringLiteral("1/2"),
		QStringLiteral("1/4"),
		QStringLiteral("1/4T"),
		QStringLiteral("1/8"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/16"),
		QStringLiteral("1/16T"),
		QStringLiteral("1/32")
	};
}

} // namespace lmms::gui::waveforge_detail

#endif // OPENLOOPS_WAVEFORGE_VIEW_INTERNAL_H
