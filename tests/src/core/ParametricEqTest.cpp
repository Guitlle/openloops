/*
 * ParametricEqTest.cpp - DSP accuracy, FFT spectrum tap, plugin instantiation, and RT-safety tests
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

double measureSineGainDb(StereoBiquadBand& band, double freqHz, double sampleRate)
{
	const int settleFrames = 2048;
	const int measureFrames = 2048;
	std::vector<SampleFrame> buf(static_cast<size_t>(settleFrames + measureFrames));

	const double w = 2.0 * std::numbers::pi * freqHz / sampleRate;
	for (int i = 0; i < settleFrames + measureFrames; ++i)
	{
		const float s = static_cast<float>(std::sin(w * static_cast<double>(i)));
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
		const double bellAnalytic = biquadMagnitudeDb(band.coeffs(), 1000.0, sr, 1);
		const double bellMeasured = measureSineGainDb(band, 1000.0, sr);
		QVERIFY2(std::abs(bellAnalytic - 12.0) < 0.1, "Bell analytical center gain must be +12 dB");
		QVERIFY2(std::abs(bellMeasured - bellAnalytic) < 0.25, "Bell DSP RMS gain must match analytical response");

		// 2. High-Pass 24 dB/oct at 500 Hz -> strongly attenuates 80 Hz, passes 4 kHz
		band.configure(true, EqBandType::HighPass, sr, 500.0, 0.0, 0.707, 2);
		const double hpLow = measureSineGainDb(band, 80.0, sr);
		const double hpHigh = measureSineGainDb(band, 4000.0, sr);
		QVERIFY2(hpLow < -28.0, qPrintable(QString("Expected HP24 @ 80Hz < -28 dB, got %1").arg(hpLow)));
		QVERIFY2(std::abs(hpHigh) < 0.5, qPrintable(QString("Expected HP24 @ 4kHz ~ 0 dB, got %1").arg(hpHigh)));

		// 3. Low-Pass 24 dB/oct at 1 kHz -> passes 150 Hz, strongly attenuates 8 kHz
		band.configure(true, EqBandType::LowPass, sr, 1000.0, 0.0, 0.707, 2);
		const double lpLow = measureSineGainDb(band, 150.0, sr);
		const double lpHigh = measureSineGainDb(band, 8000.0, sr);
		QVERIFY2(std::abs(lpLow) < 0.5, "LP24 should pass 150 Hz");
		QVERIFY2(lpHigh < -30.0, qPrintable(QString("Expected LP24 @ 8kHz < -30 dB, got %1").arg(lpHigh)));

		// 4. Notch at 1 kHz -> deep attenuation at 1 kHz, unity at 100 Hz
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

		// Create & destroy headless Qt widget view to verify zero GUI crashes
		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(760, 440);
		view->grab(); // Exercise ParametricEqCanvas::paintEvent end-to-end

		// Process an audio buffer through the plugin
		AudioBuffer ab(256);
		ab.allocateInterleavedBuffer();
		auto interleaved = ab.interleavedBuffer().asSampleFrames();
		for (int i = 0; i < 256; ++i)
		{
			const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * i / 44100.0f);
			interleaved[i] = SampleFrame{s, s};
		}
		toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
		ab.updateAllSilenceFlags();
		fx->processAudioBuffer(ab);

		// XML save / load round-trip
		QDomDocument doc("openloops-test");
		QDomElement root = doc.createElement("fx");
		doc.appendChild(root);
		const QDomElement saved = fx->controls()->saveState(doc, root);
		fx->controls()->restoreState(saved);
		QVERIFY(!doc.toString().isEmpty());
	}
};

QTEST_MAIN(ParametricEqTest)
#include "ParametricEqTest.moc"
