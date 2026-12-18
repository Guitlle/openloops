/*
 * SlicerTTest.cpp - Unit and GUI tests for SlicerT deep horizontal zoom, panning, and slicing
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

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "SampleFrame.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

bool writeRhythmicSongWav(const QString& path, int sampleRate, double durationSeconds)
{
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }

	const int totalFrames = static_cast<int>(std::llround(durationSeconds * sampleRate));
	const uint32_t dataBytes = static_cast<uint32_t>(totalFrames * 2 * 2); // stereo 16-bit PCM
	const uint32_t riffSize = 4u + (8u + 16u) + (8u + dataBytes);

	auto writeU32 = [&](uint32_t v) {
		const char b[4] = {
			static_cast<char>(v & 0xFFu),
			static_cast<char>((v >> 8) & 0xFFu),
			static_cast<char>((v >> 16) & 0xFFu),
			static_cast<char>((v >> 24) & 0xFFu)
		};
		f.write(b, 4);
	};
	auto writeU16 = [&](uint16_t v) {
		const char b[2] = {
			static_cast<char>(v & 0xFFu),
			static_cast<char>((v >> 8) & 0xFFu)
		};
		f.write(b, 2);
	};

	f.write("RIFF", 4);
	writeU32(riffSize);
	f.write("WAVE", 4);

	f.write("fmt ", 4);
	writeU32(16u);
	writeU16(1u); // PCM
	writeU16(2u); // Stereo
	writeU32(static_cast<uint32_t>(sampleRate));
	writeU32(static_cast<uint32_t>(sampleRate * 4));
	writeU16(4u);
	writeU16(16u);

	f.write("data", 4);
	writeU32(dataBytes);

	// Generate realistic dense transient hits every ~0.25s (4 per second) with varying pitch & envelope
	constexpr double kTwoPi = 6.2831853071795864769;
	const int hitPeriod = std::max(1, sampleRate / 4);
	std::vector<int16_t> chunk;
	chunk.reserve(16384 * 2);

	for (int i = 0; i < totalFrames; ++i)
	{
		const int hitIdx = i / hitPeriod;
		const int posInHit = i % hitPeriod;
		const double tHit = static_cast<double>(posInHit) / sampleRate;
		const double env = std::exp(-tHit * 26.0);
		const double freq = (hitIdx % 4 == 0) ? 75.0 : ((hitIdx % 2 == 0) ? 180.0 : 420.0);
		const double transient = (posInHit < 120) ? (0.45 * std::sin(kTwoPi * 1900.0 * tHit)) : 0.0;
		const double sample = std::clamp(0.85 * env * std::sin(kTwoPi * freq * tHit) + transient, -1.0, 1.0);
		const int16_t pcm = static_cast<int16_t>(std::lround(sample * 32767.0));
		chunk.push_back(pcm);
		chunk.push_back(pcm);
		if (chunk.size() >= 16384 * 2)
		{
			f.write(reinterpret_cast<const char*>(chunk.data()), static_cast<qint64>(chunk.size() * sizeof(int16_t)));
			chunk.clear();
		}
	}
	if (!chunk.empty())
	{
		f.write(reinterpret_cast<const char*>(chunk.data()), static_cast<qint64>(chunk.size() * sizeof(int16_t)));
	}
	return true;
}

QWidget* findWaveformWidget(QWidget* view)
{
	for (auto* child : view->findChildren<QWidget*>())
	{
		if (child->metaObject()->className() == QByteArray("lmms::gui::SlicerTWaveform"))
		{
			return child;
		}
	}
	return nullptr;
}

} // namespace

class SlicerTTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		QDir::addSearchPath("artwork", QStringLiteral(":/artwork"));
		QDir::addSearchPath("artwork", QStringLiteral(QT_TESTCASE_SOURCEDIR) + "/../data/themes/default");
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testLongSongZoomPanAndSliceEditing()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString longSongWav = tmp.path() + "/long_song_60s.wav";
		QVERIFY(writeRhythmicSongWav(longSongWav, 44100, 60.0));

		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* inst = track->loadInstrument(QStringLiteral("slicert"));
		QVERIFY2(inst != nullptr, "Failed to load SlicerT plugin");

		inst->loadFile(longSongWav);

		double durationSec = 0.0;
		int slices = 0;
		QVERIFY(QMetaObject::invokeMethod(inst, "sampleDurationSeconds", Qt::DirectConnection,
			Q_RETURN_ARG(double, durationSec)));
		QVERIFY(QMetaObject::invokeMethod(inst, "sliceCount", Qt::DirectConnection,
			Q_RETURN_ARG(int, slices)));
		QVERIFY2(std::abs(durationSec - 60.0) < 0.1,
			qPrintable(QStringLiteral("Expected ~60s sample, got %1s").arg(durationSec)));
		QVERIFY2(slices >= 40,
			qPrintable(QStringLiteral("Expected dense slices on 60s rhythmic song, got %1").arg(slices)));

		// Create GUI view and verify top-bar zoom controls + waveform widget
		std::unique_ptr<gui::PluginView> view(inst->createView(nullptr));
		QVERIFY(view != nullptr);
		view->resize(760, 440);
		view->show();
		QApplication::processEvents();

		QWidget* wf = findWaveformWidget(view.get());
		QVERIFY2(wf != nullptr, "SlicerTWaveform child widget not found");

		QPushButton* zoomInBtn = nullptr;
		QPushButton* zoomOutBtn = nullptr;
		QPushButton* zoomFitBtn = nullptr;
		for (auto* btn : view->findChildren<QPushButton*>())
		{
			if (btn->text() == QStringLiteral("+")) { zoomInBtn = btn; }
			else if (btn->text() == QStringLiteral("-")) { zoomOutBtn = btn; }
			else if (btn->text() == QStringLiteral("Fit")) { zoomFitBtn = btn; }
		}
		QVERIFY(zoomInBtn != nullptr && zoomOutBtn != nullptr && zoomFitBtn != nullptr);
		QVERIFY(zoomOutBtn->x() >= 160);
		QVERIFY(zoomOutBtn->x() + zoomOutBtn->width() <= zoomInBtn->x());
		QVERIFY(zoomInBtn->x() + zoomInBtn->width() <= zoomFitBtn->x());

		QLabel* infoLabel = view->findChild<QLabel*>();
		QVERIFY(infoLabel != nullptr);
		QVERIFY2(infoLabel->text().contains(QStringLiteral("1.0×")),
			qPrintable(QStringLiteral("Expected initial 1.0x readout, got: %1").arg(infoLabel->text())));

		auto getView = [&]() {
			double s = 0.0, e = 1.0, z = 1.0;
			QMetaObject::invokeMethod(wf, "viewStart", Qt::DirectConnection, Q_RETURN_ARG(double, s));
			QMetaObject::invokeMethod(wf, "viewEnd", Qt::DirectConnection, Q_RETURN_ARG(double, e));
			QMetaObject::invokeMethod(wf, "zoomFactor", Qt::DirectConnection, Q_RETURN_ARG(double, z));
			return std::tuple<double, double, double>{s, e, z};
		};

		const QString shotDir = qEnvironmentVariable("OPENLOOPS_SLICERT_SCREENSHOT_DIR");
		if (!shotDir.isEmpty())
		{
			QDir().mkpath(shotDir);
			view->grab().save(shotDir + "/slicert_zoom_1x.png");
		}

		// 1. Zoom in via top-bar '+' button
		zoomInBtn->click();
		QApplication::processEvents();
		auto [s1, e1, z1] = getView();
		QVERIFY2(z1 > 1.5, qPrintable(QStringLiteral("Expected zoom > 1.5x after '+', got %1").arg(z1)));
		QVERIFY(s1 > 0.0 && e1 < 1.0);

		// 2. Deep horizontal zoom via wheel events anchored at 25% of editor width (well past old 7.7x cap!)
		const QPointF editorAnchor(wf->width() * 0.25, wf->height() * 0.65);
		const double anchorSongPosBefore = s1 + 0.25 * (e1 - s1);
		for (int i = 0; i < 20; ++i)
		{
			QWheelEvent we(
				editorAnchor, wf->mapToGlobal(editorAnchor.toPoint()),
				QPoint(0, 0), QPoint(0, 120),
				Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(wf, &we);
		}
		QApplication::processEvents();

		auto [s2, e2, z2] = getView();
		QVERIFY2(z2 > 100.0, qPrintable(QStringLiteral("Expected deep zoom > 100x, got %1").arg(z2)));
		const double anchorSongPosAfter = s2 + 0.25 * (e2 - s2);
		QVERIFY2(std::abs(anchorSongPosAfter - anchorSongPosBefore) < 0.002,
			qPrintable(QStringLiteral("Zoom anchor drifted: before=%1 after=%2")
				.arg(anchorSongPosBefore).arg(anchorSongPosAfter)));

		// 3. Pan via Shift+Wheel and verify clamped bounds
		QWheelEvent panEvent(
			editorAnchor, wf->mapToGlobal(editorAnchor.toPoint()),
			QPoint(0, 0), QPoint(0, -240),
			Qt::NoButton, Qt::ShiftModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(wf, &panEvent);
		QApplication::processEvents();
		auto [s3, e3, z3] = getView();
		QVERIFY2(s3 > s2, qPrintable(QStringLiteral("Expected Shift+Wheel to pan right: s2=%1 s3=%2").arg(s2).arg(s3)));
		QVERIFY(std::abs((e3 - s3) - (e2 - s2)) < 1e-6);

		// 4. Click minimap near 5% of the song (where dense slices live!) to jump there immediately
		const QPointF minimapJumpPos(5 + (wf->width() - 10) * 0.05, 22);
		QMouseEvent jumpPress(
			QEvent::MouseButtonPress, minimapJumpPos, wf->mapToGlobal(minimapJumpPos.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QMouseEvent jumpRelease(
			QEvent::MouseButtonRelease, minimapJumpPos, wf->mapToGlobal(minimapJumpPos.toPoint()),
			Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QCoreApplication::sendEvent(wf, &jumpPress);
		QCoreApplication::sendEvent(wf, &jumpRelease);
		QApplication::processEvents();
		auto [s4, e4, z4] = getView();
		const double center4 = 0.5 * (s4 + e4);
		QVERIFY2(std::abs(center4 - 0.05) < 0.01,
			qPrintable(QStringLiteral("Expected minimap click to center near 0.05, got %1").arg(center4)));

		// Zoom out slightly to ~35x for a super clear inspection screenshot of dense slices + slice badges
		zoomFitBtn->click();
		QApplication::processEvents();
		// Zoom into the first few seconds (~0:01.0 to 0:03.5 -> ~24x)
		const QPointF leftAnchor(wf->width() * 0.04, wf->height() * 0.65);
		for (int i = 0; i < 14; ++i)
		{
			QWheelEvent we(
				leftAnchor, wf->mapToGlobal(leftAnchor.toPoint()),
				QPoint(0, 0), QPoint(0, 120),
				Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(wf, &we);
		}
		QApplication::processEvents();

		if (!shotDir.isEmpty())
		{
			view->grab().save(shotDir + "/slicert_zoom_deep.png");
			view->resize(516, 400);
			QApplication::processEvents();
			view->grab().save(shotDir + "/slicert_zoom_minwidth.png");
			view->resize(760, 440);
			QApplication::processEvents();
		}

		// 5. Double-click in editor adds a slice and updates readout live
		int slicesBeforeAdd = 0;
		QMetaObject::invokeMethod(inst, "sliceCount", Qt::DirectConnection, Q_RETURN_ARG(int, slicesBeforeAdd));
		const QPointF addPos(wf->width() * 0.5, wf->height() * 0.65);
		QMouseEvent dblClick(
			QEvent::MouseButtonDblClick, addPos, wf->mapToGlobal(addPos.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(wf, &dblClick);
		QApplication::processEvents();
		int slicesAfterAdd = 0;
		QMetaObject::invokeMethod(inst, "sliceCount", Qt::DirectConnection, Q_RETURN_ARG(int, slicesAfterAdd));
		QCOMPARE(slicesAfterAdd, slicesBeforeAdd + 1);

		// 6. Fit button resets view to 0..1
		zoomFitBtn->click();
		QApplication::processEvents();
		auto [sFit, eFit, zFit] = getView();
		QVERIFY(std::abs(sFit) < 1e-6 && std::abs(eFit - 1.0) < 1e-6 && std::abs(zFit - 1.0) < 1e-4);

		// 7. Audio render sanity check (including fadeOut = 0 guard — must stay finite!)
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> buf(static_cast<std::size_t>(fpp));
		Note n(TimePos(48), TimePos(0), track->baseNote() + 1, DefaultVolume, DefaultPanning);
		auto* nph = NotePlayHandleManager::acquire(track, 0, fpp * 2, n);
		inst->playNote(nph, buf.data());
		for (const auto& frame : buf)
		{
			QVERIFY(std::isfinite(frame[0]) && std::isfinite(frame[1]));
		}
		inst->deleteNotePluginData(nph);
		NotePlayHandleManager::release(nph);

		view.reset();
		song->clearProject();
	}
};

QTEST_MAIN(SlicerTTest)
#include "SlicerTTest.moc"
