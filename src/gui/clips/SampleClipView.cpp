/*
 * SampleClipView.cpp
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */
 
#include "SampleClipView.h"

#include <QApplication>
#include <QGraphicsView>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "AudioTools.h"
#include "AutomationEditor.h"
#include "Engine.h"
#include "FileDialog.h"
#include "FontHelper.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "PathUtil.h"
#include "SampleClip.h"
#include "SampleThumbnailRenderer.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"
#include "embed.h"

namespace lmms::gui
{


SampleClipView::SampleClipView( SampleClip * _clip, TrackView * _tv ) :
	ClipView( _clip, _tv ),
	m_clip( _clip ),
	m_paintPixmap(),
	m_paintPixmapXPosition(0)
{
	auto renameLineEditScene = new QGraphicsScene{};
	m_renameLineEdit = new QLineEdit{m_clip->getName(), nullptr};

	// update UI and tooltip
	updateSample();

	// Initialize renaming-related data
	{
		m_renameLineEdit->setFont(adjustedToPixelSize(font(), DEFAULT_FONT_SIZE));
		m_renameLineEdit->setReadOnly(true);

		m_renameLineEditView = new QGraphicsView{};
		m_renameLineEditView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		m_renameLineEditView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		m_renameLineEditView->setAttribute(Qt::WA_TransparentForMouseEvents, true);
		m_renameLineEditView->setScene(renameLineEditScene);

		m_renameLineEditView->setStyleSheet("background: transparent; border: 0px;");

		renameLineEditScene->addWidget(m_renameLineEdit);

		auto mainLayout = new QVBoxLayout{this};
		mainLayout->setContentsMargins(0, 0, 0, 0);
		mainLayout->setSpacing(0);

		mainLayout->addWidget(m_renameLineEditView, 0, Qt::AlignTop | Qt::AlignLeft);

		m_renameLineEditView->hide();

		connect(m_renameLineEdit, &QLineEdit::editingFinished, this, &SampleClipView::renameFinished);
	}


	// track future changes of SampleClip
	connect(m_clip, SIGNAL(sampleChanged()), this, SLOT(updateSample()));

	connect(m_clip, SIGNAL(wasReversed()), this, SLOT(update()));

	setStyle( QApplication::style() );
}

void SampleClipView::keyPressEvent(QKeyEvent* ke)
{
	// Only care about key inputs if in rename process
	if (!m_inRename)
	{
		ClipView::keyPressEvent(ke);
		return;
	}

	if (ke->key() == Qt::Key_Enter || ke->key() == Qt::Key_Return)
	{
		renameFinished();
	}
	else if (ke->key() == Qt::Key_Escape)
	{
		m_renameCancelled = true;
		renameFinished();
	}
	else
	{
		ke->ignore();
	}
}

void SampleClipView::updateSample()
{
	update();

	// set tooltip to filename so that user can see what sample this
	// sample-clip contains
	setToolTip(
		!m_clip->m_sample.sampleFile().isEmpty()
			? PathUtil::toAbsolute(m_clip->m_sample.sampleFile())
			: tr("Double-click to open Audio Recorder & Clip Editor")
	);
}




void SampleClipView::constructContextMenu(QMenu* cm)
{
	cm->addSeparator();

	const bool hasSample = m_clip->sample().sampleSize() > 0;

	cm->addAction(tr("Open Audio Recorder && Clip Editor..."), this, &SampleClipView::openAudioClipEditor);

	cm->addAction(tr("Replace audio file..."), this, &SampleClipView::replaceAudioFile);

	cm->addSeparator();

	auto* normAct = cm->addAction(tr("Normalize (-0.1 dB)"), this, &SampleClipView::normalizeClip);
	normAct->setEnabled(hasSample);

	auto* trimAct = cm->addAction(tr("Trim leading/trailing silence"), this, &SampleClipView::trimClipSilence);
	trimAct->setEnabled(hasSample);

	auto* fitMenu = cm->addMenu(tr("Fit to tempo (keep pitch)"));
	fitMenu->setEnabled(hasSample);
	for (double bars : {0.5, 1.0, 2.0, 4.0, 8.0})
	{
		const QString label = bars < 1.0 ? tr("Fit to 1/2 Bar") : tr("Fit to %1 Bar%2").arg(static_cast<int>(bars)).arg(bars > 1.0 ? QStringLiteral("s") : QStringLiteral(""));
		fitMenu->addAction(label, this, [this, bars]() {
			if (m_clip->sample().sampleSize() == 0) { return; }
			Song* song = Engine::getSong();
			const double bpm = song ? static_cast<double>(song->getTempo()) : 120.0;
			const int num = song ? song->getTimeSigModel().getNumerator() : 4;
			const int den = song ? song->getTimeSigModel().getDenominator() : 4;
			auto stretched = AudioTools::fitToBars(m_clip->sample().buffer(), bars, bpm, num, den);
			m_clip->setSampleBuffer(stretched);
			m_clip->setAutoResize(true);
			m_clip->updateLength();
			update();
		});
	}
	fitMenu->addSeparator();
	fitMenu->addAction(tr("Auto-match project BPM"), this, [this]() {
		if (m_clip->sample().sampleSize() == 0) { return; }
		Song* song = Engine::getSong();
		const double targetBpm = song ? static_cast<double>(song->getTempo()) : 120.0;
		const float detectedBpm = AudioTools::estimateBpm(m_clip->sample().buffer());
		if (detectedBpm > 20.0f)
		{
			auto stretched = AudioTools::fitToTempo(m_clip->sample().buffer(), detectedBpm, targetBpm);
			m_clip->setSampleBuffer(stretched);
			m_clip->setAutoResize(true);
			m_clip->updateLength();
			update();
		}
	});

	auto* warpAct = cm->addAction(
		m_clip->isWarped() ? tr("⚡ Warp to Project BPM (Active: %1 BPM)").arg(m_clip->sourceBpm(), 0, 'f', 1)
		                   : tr("⚡ Warp to Project BPM (Non-Destructive)"),
		this, [this]() {
			if (m_clip->isWarped())
			{
				m_clip->setWarpMode(WarpMode::Off);
			}
			else
			{
				m_clip->warpToProjectBpm(m_clip->lastActiveWarpMode());
			}
			update();
		});
	warpAct->setCheckable(true);
	warpAct->setChecked(m_clip->isWarped());
	warpAct->setEnabled(hasSample);

	auto* warpModeMenu = cm->addMenu(tr("Warp Mode"));
	warpModeMenu->setEnabled(hasSample);
	auto addWarpOpt = [&](const QString& label, WarpMode mode) {
		auto* a = warpModeMenu->addAction(label, this, [this, mode]() {
			if (mode == WarpMode::Off) { m_clip->setWarpMode(WarpMode::Off); }
			else { m_clip->warpToProjectBpm(mode); }
			update();
		});
		a->setCheckable(true);
		a->setChecked(m_clip->warpMode() == mode);
	};
	addWarpOpt(tr("Off"), WarpMode::Off);
	addWarpOpt(tr("Tonal (Backing/Vocals)"), WarpMode::Tonal);
	addWarpOpt(tr("Beats (Drums)"), WarpMode::Beats);
	addWarpOpt(tr("Re-Pitch (Tape)"), WarpMode::RePitch);

	auto* sliceMenu = cm->addMenu(tr("Slice at transients (Auto-Slice)"));
	sliceMenu->setEnabled(hasSample);
	for (const auto& [label, sens] : std::array<std::pair<QString, float>, 3>{
		{ {tr("Low sensitivity (major hits)"), 0.25f},
		  {tr("Medium sensitivity (default)"), 0.50f},
		  {tr("High sensitivity (fine slices)"), 0.80f} } })
	{
		sliceMenu->addAction(label, this, [this, sens]() {
			if (m_clip->sample().sampleSize() == 0) { return; }
			AudioTools::sliceAtTransients(m_clip, sens);
			update();
		});
	}

	cm->addAction(
		embed::getIconPixmap("flip_x"),
		tr("Reverse sample"),
		this,
		SLOT(reverseSample())
	);

	auto* declickMenu = cm->addMenu(tr("Declicking mode"));
	auto addDeclickOpt = [&](const QString& label, DeclickMode mode) {
		auto* a = declickMenu->addAction(label, this, [this, mode]() {
			m_clip->setDeclickMode(mode);
			update();
		});
		a->setCheckable(true);
		a->setChecked(m_clip->declickMode() == mode);
	};
	addDeclickOpt(tr("None"), DeclickMode::None);
	addDeclickOpt(tr("Transient (2 ms)"), DeclickMode::Transient);
	addDeclickOpt(tr("Generic (5 ms)"), DeclickMode::Generic);
	addDeclickOpt(tr("Smooth (15 ms)"), DeclickMode::Smooth);

	auto* phaseAct = cm->addAction(tr("Invert polarity (Ø)"), this, [this](bool checked) {
		m_clip->setInvertPhase(checked);
		update();
	});
	phaseAct->setCheckable(true);
	phaseAct->setChecked(m_clip->invertPhase());

	auto* swapAct = cm->addAction(tr("Swap stereo (L↔R)"), this, [this](bool checked) {
		m_clip->setSwapStereo(checked);
		update();
	});
	swapAct->setCheckable(true);
	swapAct->setChecked(m_clip->swapStereo());

	auto* monoAct = cm->addAction(tr("Mono sum"), this, [this](bool checked) {
		m_clip->setMonoSum(checked);
		update();
	});
	monoAct->setCheckable(true);
	monoAct->setChecked(m_clip->monoSum());

	auto* uniqueAct = cm->addAction(tr("Make unique copy"), this, &SampleClipView::makeClipUnique);
	uniqueAct->setEnabled(hasSample);

	if (auto* st = dynamic_cast<SampleTrack*>(m_clip->getTrack()))
	{
		auto* xfAct = cm->addAction(tr("Auto-crossfade overlapping clips"), this, [st](bool checked) {
			st->setAutoCrossfadeEnabled(checked);
		});
		xfAct->setCheckable(true);
		xfAct->setChecked(st->autoCrossfadeEnabled());

		auto* takeMenu = cm->addMenu(tr("Take Lanes & Comping"));
		if (m_clip->takeLane() > 0 && hasSample)
		{
			takeMenu->addAction(tr("Comp full clip to Main Lane (Lane 0)"), this, [this, st]() {
				st->compRegionFromTake(m_clip->takeLane(), m_clip->startPosition(), m_clip->endPosition());
			});
			const bool isSolo = (st->soloTakeLane() == m_clip->takeLane());
			auto* soloAct = takeMenu->addAction(
				isSolo ? tr("Clear Take Lane Solo") : tr("Solo Take Lane %1").arg(m_clip->takeLane()),
				this, [this, st, isSolo]() {
					st->setSoloTakeLane(isSolo ? -1 : m_clip->takeLane());
				});
			soloAct->setCheckable(true);
			soloAct->setChecked(isSolo);
			takeMenu->addSeparator();
		}
		else if (st->soloTakeLane() >= 0)
		{
			takeMenu->addAction(tr("Clear Take Lane Solo"), this, [st]() {
				st->setSoloTakeLane(-1);
			});
			takeMenu->addSeparator();
		}

		auto* expAct = takeMenu->addAction(tr("Show Take Lanes"), this, [st](bool checked) {
			st->setTakeLanesExpanded(checked);
		});
		expAct->setCheckable(true);
		expAct->setChecked(st->takeLanesExpanded());
		takeMenu->addSeparator();

		const int maxLane = std::max(1, st->numTakeLanes()) + 1;
		for (int l = 0; l <= std::min(maxLane, 8); ++l)
		{
			const QString lbl = (l == 0) ? tr("Move to Main Comp Lane (0)") : tr("Move to Take Lane %1").arg(l);
			auto* mAct = takeMenu->addAction(lbl, this, [this, st, l]() {
				m_clip->setTakeLane(l);
				if (l > 0) { st->setTakeLanesExpanded(true); }
				emit st->takeLanesChanged();
			});
			mAct->setCheckable(true);
			mAct->setChecked(m_clip->takeLane() == l);
		}
	}

	auto* resetAudioAct = cm->addAction(tr("Reset clip audio properties"), this, [this]() {
		m_clip->resetAudioProperties();
		update();
	});
	resetAudioAct->setEnabled(hasSample);

	cm->addSeparator();

	cm->addAction(
		embed::getIconPixmap("automation_ghost_note"),
		tr("Set as ghost in automation editor"),
		this,
		SLOT(setAutomationGhost())
	);

	cm->addSeparator();

	auto resetNameAction = cm->addAction(
			embed::getIconPixmap("reload"),
			tr("Reset name"),
			this,
			SLOT(resetClipName()));
	resetNameAction->setEnabled(m_clip->sampleLength() != 0);

	auto renameAction = cm->addAction(
			embed::getIconPixmap("edit_rename"),
			tr("Change name"),
			this,
			SLOT(renameClip()));
	renameAction->setEnabled(m_clip->sampleLength() != 0);
}

double SampleClipView::clipDurationMs() const
{
	const double ticks = static_cast<double>(std::max<tick_t>(1, m_clip->length().getTicks()));
	const double sr = m_clip->sample().sampleRate() > 0 ? static_cast<double>(m_clip->sample().sampleRate()) : 44100.0;
	const double frames = ticks * static_cast<double>(Engine::framesPerTick(static_cast<sample_rate_t>(sr)));
	return (frames / sr) * 1000.0;
}

QRect SampleClipView::fadeInHandleRect() const
{
	const double durMs = clipDurationMs();
	const int fx = durMs > 0.0
		? std::clamp(static_cast<int>(std::lround((m_clip->fadeInMs() / durMs) * width())), 0, std::max(0, width() - 10))
		: 0;
	return QRect(fx + 2, 2, 9, 9);
}

QRect SampleClipView::fadeOutHandleRect() const
{
	const double durMs = clipDurationMs();
	const int fw = durMs > 0.0
		? std::clamp(static_cast<int>(std::lround((m_clip->fadeOutMs() / durMs) * width())), 0, std::max(0, width() - 10))
		: 0;
	return QRect(std::max(0, width() - fw - 11), 2, 9, 9);
}

QRect SampleClipView::gainHandleRect() const
{
	return QRect(std::max(0, width() / 2 - 5), 2, 10, 8);
}




void SampleClipView::dragEnterEvent( QDragEnterEvent * _dee )
{
	if( StringPairDrag::processDragEnterEvent( _dee,
					"samplefile,sampledata" ) == false )
	{
		ClipView::dragEnterEvent( _dee );
	}
}






void SampleClipView::dropEvent( QDropEvent * _de )
{
	if( StringPairDrag::decodeKey( _de ) == "samplefile" )
	{
		m_clip->setSampleFile( StringPairDrag::decodeValue( _de ) );
		_de->accept();
	}
	else if( StringPairDrag::decodeKey( _de ) == "sampledata" )
	{
		m_clip->setSampleBuffer(SampleBuffer::fromBase64(StringPairDrag::decodeValue(_de)));
		m_clip->updateLength();
		update();
		_de->accept();
	}
	else
	{
		ClipView::dropEvent( _de );
	}
}




void SampleClipView::mousePressEvent( QMouseEvent * _me )
{
	if( _me->button() == Qt::LeftButton &&
		_me->modifiers() & Qt::ControlModifier &&
		_me->modifiers() & Qt::ShiftModifier )
	{
		m_clip->toggleRecord();
		return;
	}

	if (_me->button() == Qt::LeftButton
		&& !m_trackView->trackContainerView()->knifeMode()
		&& m_clip->sample().sampleSize() > 0)
	{
		const QPoint pos = _me->position().toPoint();
		if (width() >= 40 && fadeInHandleRect().adjusted(-2, -2, 2, 2).contains(pos))
		{
			m_audioDragMode = AudioDragMode::FadeIn;
			m_audioDragStartPos = pos;
			m_audioDragInitialValue = m_clip->fadeInMs();
			_me->accept();
			return;
		}
		if (width() >= 40 && fadeOutHandleRect().adjusted(-2, -2, 2, 2).contains(pos))
		{
			m_audioDragMode = AudioDragMode::FadeOut;
			m_audioDragStartPos = pos;
			m_audioDragInitialValue = m_clip->fadeOutMs();
			_me->accept();
			return;
		}
		if (width() >= 64 && gainHandleRect().adjusted(-2, -2, 2, 2).contains(pos))
		{
			m_audioDragMode = AudioDragMode::Gain;
			m_audioDragStartPos = pos;
			m_audioDragInitialValue = m_clip->gainDb();
			_me->accept();
			return;
		}
		// Shift + Drag on a Take Lane clip swipe-comps that exact time range into Lane 0 (Main Comp Lane)
		if ((_me->modifiers() & Qt::ShiftModifier) && m_clip->takeLane() > 0 && width() > 4)
		{
			m_audioDragMode = AudioDragMode::SwipeComp;
			m_swipeStartX = std::clamp(pos.x(), 0, width());
			m_swipeCurX = m_swipeStartX;
			setCursor(Qt::IBeamCursor);
			update();
			_me->accept();
			return;
		}
		// Alt + Drag slips audio content inside clip boundaries (Slip tool)
		if (_me->modifiers() & Qt::AltModifier)
		{
			m_audioDragMode = AudioDragMode::Slip;
			m_audioDragStartPos = pos;
			m_audioDragInitialOffset = m_clip->startTimeOffset();
			setCursor(Qt::SizeHorCursor);
			_me->accept();
			return;
		}
	}

	if( _me->button() == Qt::MiddleButton && _me->modifiers() == Qt::ControlModifier )
	{
		auto sClip = dynamic_cast<SampleClip*>(getClip());
		if( sClip )
		{
			sClip->updateTrackClips();
		}
	}
	ClipView::mousePressEvent( _me );
}

void SampleClipView::mouseMoveEvent(QMouseEvent* _me)
{
	if (m_audioDragMode != AudioDragMode::None)
	{
		const QPoint pos = _me->position().toPoint();
		const double durMs = clipDurationMs();
		if (m_audioDragMode == AudioDragMode::SwipeComp && width() > 1)
		{
			m_swipeCurX = std::clamp(pos.x(), 0, width());
			update();
			_me->accept();
			return;
		}
		if (m_audioDragMode == AudioDragMode::FadeIn && width() > 1)
		{
			const double frac = std::clamp(static_cast<double>(pos.x()) / static_cast<double>(width()), 0.0, 0.95);
			const float ms = static_cast<float>(frac * durMs);
			m_clip->setFadeInMs(ms);
			QToolTip::showText(_me->globalPosition().toPoint(), tr("Fade In: %1 ms").arg(ms, 0, 'f', 0), this);
			update();
			_me->accept();
			return;
		}
		if (m_audioDragMode == AudioDragMode::FadeOut && width() > 1)
		{
			const double frac = std::clamp(static_cast<double>(width() - pos.x()) / static_cast<double>(width()), 0.0, 0.95);
			const float ms = static_cast<float>(frac * durMs);
			m_clip->setFadeOutMs(ms);
			QToolTip::showText(_me->globalPosition().toPoint(), tr("Fade Out: %1 ms").arg(ms, 0, 'f', 0), this);
			update();
			_me->accept();
			return;
		}
		if (m_audioDragMode == AudioDragMode::Gain)
		{
			const int dy = m_audioDragStartPos.y() - pos.y();
			const float newDb = std::clamp(m_audioDragInitialValue + static_cast<float>(dy) * 0.25f, -36.0f, 24.0f);
			m_clip->setGainDb(newDb);
			QToolTip::showText(_me->globalPosition().toPoint(),
				tr("Clip Gain: %1%2 dB").arg(newDb >= 0.0f ? QStringLiteral("+") : QStringLiteral("")).arg(newDb, 0, 'f', 1),
				this);
			update();
			_me->accept();
			return;
		}
		if (m_audioDragMode == AudioDragMode::Slip && pixelsPerBar() > 0.0f)
		{
			const int dx = pos.x() - m_audioDragStartPos.x();
			const double deltaTicks = (static_cast<double>(dx) / static_cast<double>(pixelsPerBar())) * TimePos::ticksPerBar();
			const tick_t newOff = static_cast<tick_t>(std::llround(m_audioDragInitialOffset.getTicks() + deltaTicks));
			const tick_t minOff = -std::max<tick_t>(0, m_clip->sampleLength().getTicks());
			m_clip->setAutoResize(false);
			m_clip->setStartTimeOffset(TimePos(std::clamp<tick_t>(newOff, minOff, 0)));
			QToolTip::showText(_me->globalPosition().toPoint(),
				tr("Slip Offset: %1 ticks").arg(m_clip->startTimeOffset().getTicks()), this);
			update();
			_me->accept();
			return;
		}
	}

	ClipView::mouseMoveEvent(_me);
}




void SampleClipView::mouseReleaseEvent(QMouseEvent *_me)
{
	if (m_audioDragMode != AudioDragMode::None)
	{
		const AudioDragMode finishedMode = m_audioDragMode;
		m_audioDragMode = AudioDragMode::None;
		setCursor(Qt::PointingHandCursor);

		if (finishedMode == AudioDragMode::SwipeComp && width() > 2 && std::abs(m_swipeCurX - m_swipeStartX) >= 4)
		{
			if (auto* st = dynamic_cast<SampleTrack*>(m_clip->getTrack()))
			{
				const int x0 = std::min(m_swipeStartX, m_swipeCurX);
				const int x1 = std::max(m_swipeStartX, m_swipeCurX);
				const double f0 = static_cast<double>(x0) / static_cast<double>(width());
				const double f1 = static_cast<double>(x1) / static_cast<double>(width());
				const tick_t clipLen = std::max<tick_t>(1, m_clip->length().getTicks());
				const tick_t t0 = m_clip->startPosition().getTicks() + static_cast<tick_t>(std::llround(f0 * clipLen));
				const tick_t t1 = m_clip->startPosition().getTicks() + static_cast<tick_t>(std::llround(f1 * clipLen));
				if (t1 > t0)
				{
					st->compRegionFromTake(m_clip->takeLane(), TimePos(t0), TimePos(t1));
				}
			}
		}
		update();
		_me->accept();
		return;
	}
	if( _me->button() == Qt::MiddleButton && !_me->modifiers() )
	{
		auto sClip = dynamic_cast<SampleClip*>(getClip());
		if( sClip )
		{
			sClip->playbackPositionChanged();
		}
	}
	ClipView::mouseReleaseEvent( _me );
}




void SampleClipView::mouseDoubleClickEvent( QMouseEvent * )
{
	if (m_trackView->trackContainerView()->knifeMode()) { return; }

	openAudioClipEditor();
}




void SampleClipView::paintEvent( QPaintEvent * pe )
{
	QPainter painter( this );

	if( !needsUpdate() )
	{
		painter.drawPixmap(m_paintPixmapXPosition, 0, m_paintPixmap);
		paintHoverHandles(painter);
		return;
	}

	setNeedsUpdate( false );

	const auto trackViewWidth = getTrackView()->rect().width();

	// Use the clip's height to avoid artifacts when rendering while something else is overlaying the clip.
	const auto viewPortRect = QRect(0, 0, trackViewWidth * 2, rect().height());

	m_paintPixmapXPosition = std::max(0, pe->rect().x() - trackViewWidth);

	if (m_paintPixmap.isNull() || m_paintPixmap.size() != viewPortRect.size())
	{
		m_paintPixmap = QPixmap(viewPortRect.size());
	}

	QPainter p( &m_paintPixmap );

	bool muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	bool selected = isSelected();

	QLinearGradient lingrad(0, 0, 0, height());
	QColor c = painter.background().color();
	if (muted) { c = c.darker(150); }
	if (selected) { c = c.darker(150); }

	lingrad.setColorAt( 1, c.darker( 300 ) );
	lingrad.setColorAt( 0, c );

	// paint a black rectangle under the clip to prevent glitches with transparent backgrounds
	p.fillRect( rect(), QColor( 0, 0, 0 ) );

	if( gradient() )
	{
		p.fillRect( rect(), lingrad );
	}
	else
	{
		p.fillRect( rect(), c );
	}

	auto clipColor = m_clip->color().value_or(m_clip->getTrack()->color().value_or(painter.pen().brush().color()));

	p.setPen(clipColor);

	if (muted)
	{
		QColor penColor = p.pen().brush().color();
		penColor.setHsv(penColor.hsvHue(), penColor.hsvSaturation() / 4, penColor.value());
		p.setPen(penColor.darker(250));
	}
	if (selected)
	{
		p.setPen(p.pen().brush().color().darker(150));
	}

	const int spacing = BORDER_WIDTH + 1;
	const float ppb = fixedClips() ?
			( parentWidget()->width() - 2 * BORDER_WIDTH )
					/ (float) m_clip->length().getBar() :
								pixelsPerBar();

	float nom = Engine::getSong()->getTimeSigModel().getNumerator();
	float den = Engine::getSong()->getTimeSigModel().getDenominator();
	float ticksPerBar = DefaultTicksPerBar * nom / den;
	float offsetStart = m_clip->startTimeOffset() / ticksPerBar * pixelsPerBar();
	float sampleLength = m_clip->sampleLength() * ppb / ticksPerBar;

	const auto& sample = m_clip->m_sample;
	const auto sampleRextX = static_cast<int>(offsetStart) - m_paintPixmapXPosition;
	const auto param = SampleThumbnailRenderer::VisualizationParameters{.cache = m_clip->sampleThumbnailCache(),
		.rect = QRect(sampleRextX, spacing, sampleLength, height() - spacing),
		.amplification = sample.amplification(),
		.reversed = sample.reversed()};

	SampleThumbnailRenderer::visualize(p, param);

	if (!m_inRename) // Otherwise replaced by renaming QLineEdit
	{
		paintTextLabel(m_clip->getNameRef(), p);
	}
	else
	{
		m_renameLineEdit->setFixedWidth(std::min(width(), m_renameLineEditMaxWidth));
	}

	// disable antialiasing for borders, since its not needed
	p.setRenderHint( QPainter::Antialiasing, false );

	// inner border
	p.setPen( c.lighter( 135 ) );
	p.drawRect(
		-m_paintPixmapXPosition + 1,
		1,
		rect().right() - BORDER_WIDTH,
		rect().bottom() - BORDER_WIDTH );

	// outer border
	p.setPen( c.darker( 200 ) );
	p.drawRect(-m_paintPixmapXPosition, 0, rect().right(), rect().bottom());

	// draw the 'muted' pixmap only if the clip was manually muted
	if( m_clip->isMuted() )
	{
		const int spacing = BORDER_WIDTH;
		const int size = 14;
		p.drawPixmap( spacing, height() - ( size + spacing ),
			embed::getIconPixmap( "muted", size, size ) );
	}

	if ( m_marker )
	{
		p.setPen(markerColor());
		p.drawLine(m_markerPos, rect().bottom(), m_markerPos, rect().top());
	}
	// recording sample tracks is not possible at the moment

	/* if( m_clip->isRecord() )
	{
		p.setFont( pointSize<7>( p.font() ) );

		p.setPen( textShadowColor() );
		p.drawText( 10, p.fontMetrics().height()+1, "Rec" );
		p.setPen( textColor() );
		p.drawText( 9, p.fontMetrics().height(), "Rec" );

		p.setBrush( QBrush( textColor() ) );
		p.drawEllipse( 4, 5, 4, 4 );
	}*/

	p.end();

	painter.drawPixmap(m_paintPixmapXPosition, 0, m_paintPixmap);

	// Draw non-destructive fade-in / fade-out shaded envelopes & interactive handles directly on the clip
	if (m_clip->sample().sampleSize() > 0 && width() > 8)
	{
		const double durMs = clipDurationMs();
		const int w = width();
		const int h = height();
		const FadeCurve curve = m_clip->fadeCurve();

		painter.save();
		painter.setRenderHint(QPainter::Antialiasing, true);

		const float effInMs = m_clip->effectiveFadeInMs();
		const float effOutMs = m_clip->effectiveFadeOutMs();
		const bool isAutoXfIn = m_clip->autoCrossfadeInMs() > m_clip->fadeInMs();
		const bool isAutoXfOut = m_clip->autoCrossfadeOutMs() > m_clip->fadeOutMs();

		if (durMs > 0.0 && effInMs > 0.0f)
		{
			const int fw = std::clamp(static_cast<int>(std::lround((effInMs / durMs) * w)), 0, w);
			if (fw > 1)
			{
				const FadeCurve useCurve = isAutoXfIn ? FadeCurve::Smooth : curve;
				QPainterPath shade;
				shade.moveTo(0, 0);
				for (int x = 0; x <= fw; ++x)
				{
					const float t = static_cast<float>(x) / static_cast<float>(fw);
					shade.lineTo(x, static_cast<double>(h) * (1.0 - evaluateFadeCurve(t, useCurve)));
				}
				shade.lineTo(0, h);
				shade.closeSubpath();
				painter.fillPath(shade, isAutoXfIn ? QColor(14, 165, 233, 70) : QColor(0, 0, 0, 105));
				painter.setPen(QPen(isAutoXfIn ? QColor(56, 189, 248, 235) : QColor(255, 210, 90, 210), isAutoXfIn ? 1.5 : 1.2));
				for (int x = 1; x <= fw; ++x)
				{
					const float t0 = static_cast<float>(x - 1) / static_cast<float>(fw);
					const float t1 = static_cast<float>(x) / static_cast<float>(fw);
					painter.drawLine(
						QPointF(x - 1, h * (1.0 - evaluateFadeCurve(t0, useCurve))),
						QPointF(x, h * (1.0 - evaluateFadeCurve(t1, useCurve))));
				}
			}
		}

		if (durMs > 0.0 && effOutMs > 0.0f)
		{
			const int fw = std::clamp(static_cast<int>(std::lround((effOutMs / durMs) * w)), 0, w);
			if (fw > 1)
			{
				const FadeCurve useCurve = isAutoXfOut ? FadeCurve::Smooth : curve;
				const int startX = w - fw;
				QPainterPath shade;
				shade.moveTo(w, 0);
				for (int i = 0; i <= fw; ++i)
				{
					const float t = 1.0f - (static_cast<float>(i) / static_cast<float>(fw));
					shade.lineTo(startX + i, static_cast<double>(h) * (1.0 - evaluateFadeCurve(t, useCurve)));
				}
				shade.lineTo(w, h);
				shade.closeSubpath();
				painter.fillPath(shade, isAutoXfOut ? QColor(14, 165, 233, 70) : QColor(0, 0, 0, 105));
				painter.setPen(QPen(isAutoXfOut ? QColor(56, 189, 248, 235) : QColor(255, 210, 90, 210), isAutoXfOut ? 1.5 : 1.2));
				for (int i = 1; i <= fw; ++i)
				{
					const float t0 = 1.0f - (static_cast<float>(i - 1) / static_cast<float>(fw));
					const float t1 = 1.0f - (static_cast<float>(i) / static_cast<float>(fw));
					painter.drawLine(
						QPointF(startX + i - 1, h * (1.0 - evaluateFadeCurve(t0, useCurve))),
						QPointF(startX + i, h * (1.0 - evaluateFadeCurve(t1, useCurve))));
				}
			}
		}

		// Take Lane badge & active Swipe Comp highlight
		if (m_clip->takeLane() > 0)
		{
			const auto* st = dynamic_cast<const SampleTrack*>(m_clip->getTrack());
			const bool isSolo = st && st->soloTakeLane() == m_clip->takeLane();
			const QString badge = isSolo
				? QStringLiteral("T%1 SOLO").arg(m_clip->takeLane())
				: QStringLiteral("T%1").arg(m_clip->takeLane());
			const int bw = isSolo ? 44 : 20;
			painter.setPen(Qt::NoPen);
			painter.setBrush(isSolo ? QColor(34, 197, 94, 220) : QColor(2, 132, 199, 210));
			painter.drawRoundedRect(w - bw - 3, h - 14, bw, 12, 3, 3);
			painter.setPen(QColor(248, 250, 252));
			QFont f = painter.font();
			f.setPixelSize(9);
			f.setBold(true);
			painter.setFont(f);
			painter.drawText(QRect(w - bw - 3, h - 14, bw, 12), Qt::AlignCenter, badge);
		}

		// Non-destructive Warp / Pitch badge pill (top-right)
		if ((m_clip->isWarped() || std::abs(m_clip->pitchSemitones()) > 0.05f) && w >= 48)
		{
			QString pill;
			if (m_clip->isWarped())
			{
				pill = QStringLiteral("⚡%1").arg(static_cast<int>(std::lround(m_clip->sourceBpm())));
			}
			if (std::abs(m_clip->pitchSemitones()) > 0.05f)
			{
				const float st = m_clip->pitchSemitones();
				const QString pStr = QStringLiteral("%1%2st")
					.arg(st > 0.0f ? QStringLiteral("+") : QStringLiteral(""))
					.arg(st, 0, 'f', std::abs(st - std::round(st)) < 0.05f ? 0 : 1);
				pill = pill.isEmpty() ? pStr : (pill + QLatin1Char(' ') + pStr);
			}
			QFont f = painter.font();
			f.setPixelSize(9);
			f.setBold(true);
			painter.setFont(f);
			const int pw = QFontMetrics(f).horizontalAdvance(pill) + 8;
			if (pw + 6 < w)
			{
				painter.setPen(Qt::NoPen);
				painter.setBrush(m_clip->isWarped() ? QColor(2, 132, 199, 215) : QColor(124, 58, 237, 210));
				painter.drawRoundedRect(w - pw - 3, 2, pw, 12, 3, 3);
				painter.setPen(QColor(240, 249, 255));
				painter.drawText(QRect(w - pw - 3, 2, pw, 12), Qt::AlignCenter, pill);
			}
		}

		if (m_audioDragMode == AudioDragMode::SwipeComp)
		{
			const int sx = std::min(m_swipeStartX, m_swipeCurX);
			const int ex = std::max(m_swipeStartX, m_swipeCurX);
			painter.fillRect(sx, 0, std::max(2, ex - sx), h, QColor(56, 189, 248, 95));
			painter.setPen(QPen(QColor(56, 189, 248), 1.5));
			painter.drawRect(sx, 1, std::max(2, ex - sx), h - 2);
		}

		if (underMouse() || m_audioDragMode != AudioDragMode::None)
		{
			if (w >= 40)
			{
				painter.setPen(QColor(20, 24, 30, 220));
				painter.setBrush(QColor(255, 210, 90, 230));
				painter.drawEllipse(fadeInHandleRect());
				painter.drawEllipse(fadeOutHandleRect());
			}
			if (w >= 64)
			{
				painter.setPen(QColor(20, 24, 30, 220));
				painter.setBrush(std::abs(m_clip->gainDb()) > 0.05f
					? QColor(56, 189, 248, 240)
					: QColor(203, 213, 225, 210));
				painter.drawRoundedRect(gainHandleRect(), 3, 3);
			}
		}
		painter.restore();
	}

	paintHoverHandles(painter);
}




void SampleClipView::openAudioClipEditor()
{
	if (auto* mw = getGUI() ? getGUI()->mainWindow() : nullptr)
	{
		auto* parentTrack = dynamic_cast<SampleTrack*>(m_clip->getTrack());
		mw->showAudioTools(m_clip, parentTrack);
	}
}

void SampleClipView::replaceAudioFile()
{
	const QString selectedAudioFile = FileDialog::openAudioFile();
	if (selectedAudioFile.isEmpty()) { return; }

	if (!m_clip->hasSampleFileLoaded(selectedAudioFile))
	{
		auto sampleBuffer = SampleBuffer::fromFile(selectedAudioFile);
		if (sampleBuffer != SampleBuffer::emptyBuffer())
		{
			m_clip->setSampleBuffer(sampleBuffer);
			m_clip->fileChanged(selectedAudioFile);
		}
	}
	m_clip->updateLength();
}

void SampleClipView::normalizeClip()
{
	m_clip->normalizeGain(-0.1f);
	update();
}

void SampleClipView::trimClipSilence()
{
	if (m_clip->sample().sampleSize() == 0) { return; }
	auto trimmed = AudioTools::trimSilence(m_clip->sample().buffer(), -60.0f, 64);
	m_clip->setSampleBuffer(trimmed);
	m_clip->setAutoResize(true);
	m_clip->updateLength();
	update();
}

void SampleClipView::makeClipUnique()
{
	if (!m_clip || !m_clip->getTrack()) { return; }
	auto* copy = m_clip->clone();
	if (!copy) { return; }
	copy->movePosition(m_clip->endPosition());
	// Give the clone its own independent buffer copy so destructive edits never affect the original
	auto ownedBuf = std::make_shared<const SampleBuffer>(
		m_clip->sample().data(), m_clip->sample().sampleSize(), m_clip->sample().sampleRate());
	copy->setSampleBuffer(ownedBuf);
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClipView::reverseSample()
{
	m_clip->m_sample.setReversed(!m_clip->m_sample.reversed());
	m_clip->setStartTimeOffset(m_clip->length() - m_clip->startTimeOffset() - m_clip->sampleLength());
	Engine::getSong()->setModified();
	update();
}



void SampleClipView::setAutomationGhost()
{
	auto aEditor = gui::getGUI()->automationEditor();
	aEditor->setGhostSample(m_clip);
	if (auto* parent = aEditor->parentWidget())
	{
		parent->show();
		parent->raise();
	}
	aEditor->show();
	aEditor->setFocus();
}


void SampleClipView::resetClipName()
{
	m_clip->resetName();
	update();
}


void SampleClipView::renameClip()
{
	m_inRename = true;
	m_renameLineEdit->setReadOnly(false);

	m_renameLineEdit->setText(m_clip->getNameRef());

	QFontMetrics fontMetrics(font());
	// Multiply width by 1.2 to give some breathing room
	m_renameLineEditMaxWidth = fontMetrics.horizontalAdvance(m_clip->getNameRef()) * 1.2;

	m_renameLineEdit->setFixedWidth(m_renameLineEditMaxWidth);
	m_renameLineEditView->setFixedSize(m_renameLineEdit->width(), m_renameLineEdit->height());

	update();

	m_renameLineEditView->show();

	m_renameLineEditView->setFocus();
	m_renameLineEdit->selectAll();
	m_renameLineEdit->setFocus();

	update();
}



void SampleClipView::renameFinished()
{
	m_inRename = false;

	m_renameLineEdit->deselect();
	m_renameLineEdit->setReadOnly(true);
	m_renameLineEdit->setFixedWidth(m_renameLineEdit->width());

	if (!m_renameCancelled)
	{
		auto newName = m_renameLineEdit->text();

		if (!newName.isEmpty() && m_clip->getNameRef() != newName)
		{
			m_clip->setName(newName);
			m_renameLineEdit->setText(newName);
			Engine::getSong()->setModified();
		}
	}

	setFocus();
	m_renameLineEditView->hide();

	m_renameCancelled = false;

	update();
}

} // namespace lmms::gui
