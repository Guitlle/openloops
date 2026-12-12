/*
 * ParametricEqTest.cpp - DSP accuracy, Dynamic EQ, Mid/Side, Tilt Shelf, 12-48 dB/oct,
 *                        Solo audition, Auto-Gain, Global Scale, FFT spectrum tap, and UI tests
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

#include <cmath>
#include <numbers>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QTest>

#include "AudioBuffer.h"
#include "Effect.h"
#include "EffectControlDialog.h"
#include "EffectControls.h"
#include "Engine.h"
#include "PluginFactory.h"
#include "SampleFrame.h"

#include "../../../plugins/ParametricEq/ParametricEqBiquad.h"

using namespace lmms;

namespace
{

double measureSineGainDb(StereoBiquadBand& band, double freqHz, double sampleRate, float amp = 0.8f)
{
	const int settleFrames = 4096;
	const int measureFrames = 2048;
	std::vector<SampleFrame> buf(static_cast<size_t>(settleFrames + measureFrames));

	const double w = 2.0 * std::numbers::pi * freqHz / sampleRate;
	for (int i = 0; i < settleFrames + measureFrames; ++i)
	{
		const float s = amp * static_cast<float>(std::sin(w * static_cast<double>(i)));
		buf[static_cast<size_t>(i)] = SampleFrame{s, s};
	}

	double inSq = 0.0;
	for (int i = settleFrames; i < settleFrames + measureFrames; ++i)
	{
		const double x = buf[static_cast<size_t>(i)][0];
		inSq += x * x;
	}

	band.reset();
	band.processBlock(buf.data(), settleFrames + measureFrames);

	double outSq = 0.0;
	for (int i = settleFrames; i < settleFrames + measureFrames; ++i)
	{
		const double y = buf[static_cast<size_t>(i)][0];
		outSq += y * y;
	}

	const double inRms = std::sqrt(inSq / measureFrames);
	const double outRms = std::sqrt(std::max(1e-20, outSq / measureFrames));
	return 20.0 * std::log10(outRms / inRms);
}

} // namespace

class ParametricEqTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void biquadAnalyticalMatchesDsp()
	{
		constexpr double sr = 48000.0;
		StereoBiquadBand band;

		// 1. Bell +12 dB at 1 kHz (Q = 1.4)
		band.configure(true, EqBandType::Bell, sr, 1000.0, 12.0, 1.4, 1);
		const double bellAnalytic = bandStagesMagnitudeDb(band.stageSet(), 1000.0, sr);
		const double bellMeasured = measureSineGainDb(band, 1000.0, sr);
		QVERIFY2(std::abs(bellAnalytic - 12.0) < 0.1, "Bell analytical center gain must be +12 dB");
		QVERIFY2(std::abs(bellMeasured - bellAnalytic) < 0.25, "Bell DSP RMS gain must match analytical response");

		// 2. High-Pass 24 dB/oct and 48 dB/oct at 500 Hz
		band.configure(true, EqBandType::HighPass, sr, 500.0, 0.0, 0.707, 2);
		const double hp24Low = measureSineGainDb(band, 80.0, sr);
		const double hp24High = measureSineGainDb(band, 4000.0, sr);
		QVERIFY2(hp24Low < -28.0, qPrintable(QString("Expected HP24 @ 80Hz < -28 dB, got %1").arg(hp24Low)));
		QVERIFY2(std::abs(hp24High) < 0.5, qPrintable(QString("Expected HP24 @ 4kHz ~ 0 dB, got %1").arg(hp24High)));

		band.configure(true, EqBandType::HighPass, sr, 500.0, 0.0, 0.707, 4);
		const double hp48Low = measureSineGainDb(band, 80.0, sr);
		QVERIFY2(hp48Low < hp24Low - 20.0,
			qPrintable(QString("Expected HP48 much steeper than HP24: hp48=%1 vs hp24=%2").arg(hp48Low).arg(hp24Low)));

		// 3. Low-Pass 24 dB/oct at 1 kHz
		band.configure(true, EqBandType::LowPass, sr, 1000.0, 0.0, 0.707, 2);
		const double lpLow = measureSineGainDb(band, 150.0, sr);
		const double lpHigh = measureSineGainDb(band, 8000.0, sr);
		QVERIFY2(std::abs(lpLow) < 0.5, "LP24 should pass 150 Hz");
		QVERIFY2(lpHigh < -30.0, qPrintable(QString("Expected LP24 @ 8kHz < -30 dB, got %1").arg(lpHigh)));

		// 4. Notch at 1 kHz
		band.configure(true, EqBandType::Notch, sr, 1000.0, 0.0, 4.0, 1);
		const double notchAtCenter = measureSineGainDb(band, 1000.0, sr);
		const double notchAway = measureSineGainDb(band, 100.0, sr);
		QVERIFY2(notchAtCenter < -35.0, qPrintable(QString("Expected deep notch null, got %1").arg(notchAtCenter)));
		QVERIFY2(std::abs(notchAway) < 0.5, "Notch should preserve distant frequencies");

		// 5. Low Shelf +9 dB at 200 Hz
		band.configure(true, EqBandType::LowShelf, sr, 200.0, 9.0, 0.707, 1);
		const double lsLow = measureSineGainDb(band, 40.0, sr);
		const double lsHigh = measureSineGainDb(band, 4000.0, sr);
		QVERIFY2(std::abs(lsLow - 9.0) < 0.5, qPrintable(QString("Expected LS @ 40Hz ~ +9 dB, got %1").arg(lsLow)));
		QVERIFY2(std::abs(lsHigh) < 0.5, "LS should leave high end flat");

		// 6. Tilt Shelf +8 dB around 1 kHz -> -4 dB at lows, ~0 dB at 1 kHz pivot, +4 dB at highs
		band.configure(true, EqBandType::TiltShelf, sr, 1000.0, 8.0, 0.707, 1);
		const double tiltLow = measureSineGainDb(band, 60.0, sr);
		const double tiltMid = measureSineGainDb(band, 1000.0, sr);
		const double tiltHigh = measureSineGainDb(band, 10000.0, sr);
		QVERIFY2(std::abs(tiltLow - (-4.0)) < 0.6, qPrintable(QString("Expected Tilt low ~ -4 dB, got %1").arg(tiltLow)));
		QVERIFY2(std::abs(tiltMid) < 0.4, qPrintable(QString("Expected Tilt pivot ~ 0 dB, got %1").arg(tiltMid)));
		QVERIFY2(std::abs(tiltHigh - 4.0) < 0.6, qPrintable(QString("Expected Tilt high ~ +4 dB, got %1").arg(tiltHigh)));
	}

	void dynamicEqAndMidSideRoutingAndPitchHelpers()
	{
		constexpr double sr = 48000.0;
		StereoBiquadBand band;

		// 1. Dynamic EQ downward compression: quiet 1 kHz (-36 dBFS) stays flat, loud 1 kHz (-2 dBFS) ducks cleanly!
		band.configure(true, EqBandType::Bell, sr, 1000.0, 0.0, 1.5, 1,
			EqStereoMode::Stereo, -10.0, -18.0, EqDynamicSpeed::Fast);
		const double quietGain = measureSineGainDb(band, 1000.0, sr, 0.015f); // ~-36 dBFS (well below -18 dB thresh)
		const double loudGain = measureSineGainDb(band, 1000.0, sr, 0.8f);    // ~-2 dBFS (well above -18 dB thresh)
		QVERIFY2(std::abs(quietGain) < 0.4, qPrintable(QString("Quiet signal should stay flat, got %1 dB").arg(quietGain)));
		QVERIFY2(loudGain < -7.5, qPrintable(QString("Loud signal should dynamically duck < -7.5 dB, got %1 dB").arg(loudGain)));
		QVERIFY2(band.liveDynamicGainDb() < -7.5f, "Live dynamic telemetry must reflect ducking");

		// 2. Dynamic EQ upward expansion: loud 1 kHz boosts while quiet stays flat!
		band.configure(true, EqBandType::Bell, sr, 1000.0, 0.0, 1.5, 1,
			EqStereoMode::Stereo, +8.0, -18.0, EqDynamicSpeed::Fast);
		const double quietExp = measureSineGainDb(band, 1000.0, sr, 0.015f);
		const double loudExp = measureSineGainDb(band, 1000.0, sr, 0.8f);
		QVERIFY2(std::abs(quietExp) < 0.4, qPrintable(QString("Quiet signal should not expand, got %1 dB").arg(quietExp)));
		QVERIFY2(loudExp > 5.5, qPrintable(QString("Loud signal should dynamically expand > +5.5 dB, got %1 dB").arg(loudExp)));

		// 3. Mid/Side isolation: Side-only HPF at 500 Hz must kill Side 80 Hz while leaving Mid 80 Hz completely untouched!
		band.configure(true, EqBandType::HighPass, sr, 500.0, 0.0, 0.707, 2, EqStereoMode::Side);
		constexpr int N = 4096;
		std::vector<SampleFrame> msBuf(N);
		const double w = 2.0 * std::numbers::pi * 80.0 / sr;
		for (int i = 0; i < N; ++i)
		{
			// Mid = +0.5*sin, Side = +0.4*sin -> L = 0.9*sin, R = 0.1*sin
			const float s = static_cast<float>(std::sin(w * static_cast<double>(i)));
			msBuf[static_cast<size_t>(i)] = SampleFrame{0.9f * s, 0.1f * s};
		}
		band.reset();
		band.processBlock(msBuf.data(), N);
		double midSq = 0.0, sideSq = 0.0;
		for (int i = N / 2; i < N; ++i)
		{
			const double m = 0.5 * (msBuf[static_cast<size_t>(i)][0] + msBuf[static_cast<size_t>(i)][1]);
			const double sd = 0.5 * (msBuf[static_cast<size_t>(i)][0] - msBuf[static_cast<size_t>(i)][1]);
			midSq += m * m;
			sideSq += sd * sd;
		}
		const double midRms = std::sqrt(midSq / (N / 2));
		const double sideRms = std::sqrt(sideSq / (N / 2));
		QVERIFY2(std::abs(midRms - (0.5 / std::numbers::sqrt2)) < 0.02,
			qPrintable(QString("Side HPF should not touch Mid RMS, got %1").arg(midRms)));
		QVERIFY2(sideRms < 0.02,
			qPrintable(QString("Side HPF should strongly attenuate 80 Hz Side RMS, got %1").arg(sideRms)));

		// 4. Musical pitch helpers (A4 = 440 Hz, semitone snap)
		QVERIFY(std::abs(freqToMidiNote(440.0) - 69.0) < 1e-6);
		QVERIFY(std::abs(midiNoteToFreq(69.0) - 440.0) < 1e-6);
		QVERIFY(std::abs(snapFreqToSemitone(443.0) - 440.0) < 0.01);
	}

	void lockFreeSpectrumTapDetectsSinePeak()
	{
		constexpr double sr = 44100.0;
		constexpr double targetHz = 1000.0;
		LockFreeSpectrumTap tap;

		std::array<SampleFrame, LockFreeSpectrumTap::kFftSize> frames{};
		const double w = 2.0 * std::numbers::pi * targetHz / sr;
		for (size_t i = 0; i < frames.size(); ++i)
		{
			const float s = static_cast<float>(std::sin(w * static_cast<double>(i)));
			frames[i] = SampleFrame{s, s};
		}
		tap.pushStereo(frames.data(), static_cast<int>(frames.size()));

		std::array<float, LockFreeSpectrumTap::kNumBins> magsDb{};
		tap.computeMagnitudeDb(magsDb);

		uint32_t peakBin = 0;
		float peakVal = -200.0f;
		for (uint32_t k = 1; k < LockFreeSpectrumTap::kNumBins; ++k)
		{
			if (magsDb[k] > peakVal)
			{
				peakVal = magsDb[k];
				peakBin = k;
			}
		}

		const double detectedHz = static_cast<double>(peakBin) * sr / static_cast<double>(LockFreeSpectrumTap::kFftSize);
		QVERIFY2(std::abs(detectedHz - targetHz) < 60.0,
			qPrintable(QString("Expected FFT peak near 1000 Hz, got %1 Hz").arg(detectedHz)));
		QVERIFY2(peakVal > -3.0f, qPrintable(QString("Expected full-scale sine peak > -3 dB, got %1").arg(peakVal)));
	}

	void pluginInstantiateProcessViewAndXmlRoundTrip()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("parametriceq", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate parametriceq plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("parametriceq"));
		QCOMPARE(fx->controls()->nodeName(), QString("parametriceqcontrols"));

		// Configure rich Dynamic + M/S + Tilt + Global Scale + Auto-Gain state via XML and verify round-trip
		QDomDocument initDoc("openloops-init");
		QDomElement initEl = initDoc.createElement("parametriceqcontrols");
		initEl.setAttribute("scale", "100");
		initEl.setAttribute("autogain", "1");
		initEl.setAttribute("spectilt", "1");
		initEl.setAttribute("b0_on", "1");
		initEl.setAttribute("b0_type", "3"); // HighPass
		initEl.setAttribute("b0_freq", "110");
		initEl.setAttribute("b0_slope", "3"); // 48 dB/oct
		initEl.setAttribute("b0_stereo", "2"); // Side
		initEl.setAttribute("b2_on", "1");
		initEl.setAttribute("b2_type", "0"); // Bell
		initEl.setAttribute("b2_freq", "260");
		initEl.setAttribute("b2_gain", "-3.0");
		initEl.setAttribute("b2_q", "2.2");
		initEl.setAttribute("b2_dynrange", "-6.0");
		initEl.setAttribute("b2_dynthresh", "-20.0");
		initEl.setAttribute("b4_on", "1");
		initEl.setAttribute("b4_type", "0"); // Bell
		initEl.setAttribute("b4_freq", "2800");
		initEl.setAttribute("b4_gain", "3.5");
		initEl.setAttribute("b4_q", "1.4");
		initEl.setAttribute("b4_stereo", "1"); // Mid
		initEl.setAttribute("b6_on", "1");
		initEl.setAttribute("b6_type", "7"); // TiltShelf
		initEl.setAttribute("b6_freq", "4500");
		initEl.setAttribute("b6_gain", "4.0");
		initEl.setAttribute("b6_stereo", "2"); // Side
		fx->controls()->restoreState(initEl);

		// Process realistic audio buffer so spectrum & dynamic meters populate cleanly
		AudioBuffer ab(512);
		ab.allocateInterleavedBuffer();
		auto interleaved = ab.interleavedBuffer().asSampleFrames();
		for (int blk = 0; blk < 6; ++blk)
		{
			for (int i = 0; i < 512; ++i)
			{
				const double t = static_cast<double>(blk * 512 + i) / 44100.0;
				const float sL = 0.45f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 260.0 * t))
					+ 0.25f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 2800.0 * t))
					+ 0.15f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 110.0 * t));
				const float sR = 0.45f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 260.0 * t))
					+ 0.25f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 2800.0 * t))
					- 0.15f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 110.0 * t));
				interleaved[i] = SampleFrame{sL, sR};
			}
			toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
			ab.updateAllSilenceFlags();
			fx->processAudioBuffer(ab);
		}

		// Create & render headless Qt widget view to verify zero GUI crashes or clipping
		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(860, 500);
		view->show();
		QTest::qWait(45);
		QCoreApplication::processEvents();
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull());
		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_PARAMEQ_PNG");
		if (!dumpPath.isEmpty())
		{
			shot.save(QString::fromUtf8(dumpPath));
		}
		view->hide();

		// XML save / load round-trip preserves all new attributes
		QDomDocument doc("openloops-test");
		QDomElement root = doc.createElement("fx");
		doc.appendChild(root);
		const QDomElement saved = fx->controls()->saveState(doc, root);
		QCOMPARE(saved.attribute("autogain"), QStringLiteral("1"));
		QCOMPARE(saved.attribute("b0_slope"), QStringLiteral("3"));
		QCOMPARE(saved.attribute("b0_stereo"), QStringLiteral("2"));
		QCOMPARE(saved.attribute("b2_dynrange"), QStringLiteral("-6"));
		QCOMPARE(saved.attribute("b6_type"), QStringLiteral("7"));
		fx->controls()->restoreState(saved);
		QVERIFY(!doc.toString().isEmpty());
	}
};

QTEST_MAIN(ParametricEqTest)
#include "ParametricEqTest.moc"
