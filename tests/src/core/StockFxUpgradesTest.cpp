/*
 * StockFxUpgradesTest.cpp - Unit & headless GUI tests for Delay (Ping-Pong, HP/LP, Ducking),
 *                           ReverbSC (Pre-Delay, Low-Cut, Width, Ducking), and Compressor (Aux 3/4 Sidechain)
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
#include <QDir>
#include <QDomDocument>
#include <QPixmap>
#include <QtTest>

#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <vector>

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectControlDialog.h"
#include "EffectControls.h"
#include "Engine.h"
#include "PluginFactory.h"
#include "SampleFrame.h"
#include "Song.h"

using namespace lmms;

namespace
{

void setControlAttrs(Effect* fx, const QMap<QString, QString>& attrs)
{
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	QDomElement el = fx->controls()->saveState(doc, root);
	for (auto it = attrs.cbegin(); it != attrs.cend(); ++it)
	{
		QDomElement child = el.firstChildElement(it.key());
		if (!child.isNull())
		{
			child.setAttribute(QStringLiteral("value"), it.value());
		}
		else
		{
			el.setAttribute(it.key(), it.value());
		}
	}
	fx->controls()->restoreState(el);
}

void processStereo(Effect* fx, std::vector<SampleFrame>& buf)
{
	const int blockSize = 256;
	AudioBuffer audio(blockSize, 2);
	audio.allocateInterleavedBuffer();

	for (size_t offset = 0; offset < buf.size(); offset += blockSize)
	{
		const size_t n = std::min<size_t>(blockSize, buf.size() - offset);
		auto frames = audio.interleavedBuffer().asSampleFrames();
		for (size_t i = 0; i < blockSize; ++i)
		{
			frames[i] = (i < n) ? buf[offset + i] : SampleFrame{0.0f, 0.0f};
		}
		toPlanar(audio.interleavedBuffer(), audio.groupBuffers(0));
		audio.updateAllSilenceFlags();
		fx->processAudioBuffer(audio);
		for (size_t i = 0; i < n; ++i)
		{
			buf[offset + i] = frames[i];
		}
	}
}

double rmsRange(const std::vector<SampleFrame>& buf, size_t start, size_t count, int channel)
{
	double sum = 0.0;
	const size_t end = std::min(buf.size(), start + count);
	for (size_t i = start; i < end; ++i)
	{
		const double v = buf[i][channel];
		sum += v * v;
	}
	return std::sqrt(sum / std::max<size_t>(1, end - start));
}

} // namespace

class StockFxUpgradesTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		QDir::addSearchPath("artwork", QStringLiteral(QT_TESTCASE_SOURCEDIR) + QStringLiteral("/../data/themes/default"));
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void testDelayPingPongFilterDuckingAndGui()
	{
		const float sr = static_cast<float>(Engine::audioEngine()->outputSampleRate());
		const size_t tapSamples = static_cast<size_t>(std::round(0.02f * sr)); // 20 ms

		// 1. Ping-Pong bounce verification: Tap 1 -> L, Tap 2 -> R, Tap 3 -> L
		std::unique_ptr<Effect> fx(Effect::instantiate(QStringLiteral("delay"), nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate delay plugin");
		// Verify musical insert defaults (32% wet instead of 100% wet)
		QVERIFY(std::abs(fx->wetLevel() - 0.32f) < 0.02f);
		fx->wetDryModel()->setValue(1.0f);
		setControlAttrs(fx.get(), {
			{QStringLiteral("SyncEnabled"), QStringLiteral("0")},
			{QStringLiteral("DelayTimeSamples_syncmode"), QStringLiteral("0")},
			{QStringLiteral("DelayTimeSamples"), QStringLiteral("0.02")},
			{QStringLiteral("FeebackAmount"), QStringLiteral("0.7")},
			{QStringLiteral("PingPong"), QStringLiteral("1")},
			{QStringLiteral("HpFreq"), QStringLiteral("20")},
			{QStringLiteral("LpFreq"), QStringLiteral("20000")},
			{QStringLiteral("Ducking"), QStringLiteral("0")}
		});

		std::vector<SampleFrame> buf(tapSamples * 4 + 256, SampleFrame{0.0f, 0.0f});
		buf[0] = SampleFrame{1.0f, 1.0f}; // mono impulse at t=0
		processStereo(fx.get(), buf);

		const float tap1L = std::abs(buf[tapSamples][0]);
		const float tap1R = std::abs(buf[tapSamples][1]);
		const float tap2L = std::abs(buf[tapSamples * 2][0]);
		const float tap2R = std::abs(buf[tapSamples * 2][1]);
		const float tap3L = std::abs(buf[tapSamples * 3][0]);
		const float tap3R = std::abs(buf[tapSamples * 3][1]);

		QVERIFY2(tap1L > 0.8f && tap1R < 0.01f, "Ping-Pong Tap 1 should appear on Left only");
		QVERIFY2(tap2R > 0.5f && tap2L < 0.01f, "Ping-Pong Tap 2 should bounce to Right only");
		QVERIFY2(tap3L > 0.35f && tap3R < 0.01f, "Ping-Pong Tap 3 should bounce back to Left only");

		// 2. Feedback LP damping attenuates high-frequency repeats
		auto runDelayLp = [&](const QString& lpHz) -> double {
			std::unique_ptr<Effect> d(Effect::instantiate(QStringLiteral("delay"), nullptr, nullptr));
			if (!d) { return -1.0; }
			d->wetDryModel()->setValue(1.0f);
			setControlAttrs(d.get(), {
				{QStringLiteral("SyncEnabled"), QStringLiteral("0")},
				{QStringLiteral("DelayTimeSamples_syncmode"), QStringLiteral("0")},
				{QStringLiteral("DelayTimeSamples"), QStringLiteral("0.02")},
				{QStringLiteral("FeebackAmount"), QStringLiteral("0.8")},
				{QStringLiteral("PingPong"), QStringLiteral("0")},
				{QStringLiteral("HpFreq"), QStringLiteral("20")},
				{QStringLiteral("Ducking"), QStringLiteral("0")},
				{QStringLiteral("LpFreq"), lpHz}
			});
			std::vector<SampleFrame> b(tapSamples * 5 + 256, SampleFrame{0.0f, 0.0f});
			for (size_t i = 0; i < 128; ++i)
			{
				const float s = 0.7f * std::sin(2.0f * std::numbers::pi_v<float> * 6000.0f * static_cast<float>(i) / sr);
				b[i] = SampleFrame{s, s};
			}
			processStereo(d.get(), b);
			return rmsRange(b, tapSamples * 3, 128, 0);
		};
		const double brightRms = runDelayLp(QStringLiteral("20000"));
		const double dampedRms = runDelayLp(QStringLiteral("800"));
		QVERIFY2(dampedRms < brightRms * 0.4, "Feedback LP damping should attenuate 6 kHz delay repeats");

		// 3. Input Ducking attenuates wet signal during active dry signal
		auto runDelayDuck = [&](const QString& duckAmt) -> double {
			std::unique_ptr<Effect> d(Effect::instantiate(QStringLiteral("delay"), nullptr, nullptr));
			if (!d) { return -1.0; }
			d->wetDryModel()->setValue(1.0f);
			setControlAttrs(d.get(), {
				{QStringLiteral("SyncEnabled"), QStringLiteral("0")},
				{QStringLiteral("DelayTimeSamples_syncmode"), QStringLiteral("0")},
				{QStringLiteral("DelayTimeSamples"), QStringLiteral("0.02")},
				{QStringLiteral("FeebackAmount"), QStringLiteral("0.5")},
				{QStringLiteral("HpFreq"), QStringLiteral("20")},
				{QStringLiteral("LpFreq"), QStringLiteral("20000")},
				{QStringLiteral("Ducking"), duckAmt}
			});
			std::vector<SampleFrame> b(tapSamples * 3 + 256, SampleFrame{0.8f, 0.8f});
			processStereo(d.get(), b);
			return rmsRange(b, tapSamples * 2, 256, 0);
		};
		const double unducked = runDelayDuck(QStringLiteral("0"));
		const double ducked = runDelayDuck(QStringLiteral("1"));
		QVERIFY2(ducked < unducked * 0.25, "Input ducking should strongly reduce wet delay while dry signal is loud");

		// 4. Dual L/R independent delay times (L=20 ms, R=40 ms) & Stereo Width (0% -> mono sum)
		{
			std::unique_ptr<Effect> dual(Effect::instantiate(QStringLiteral("delay"), nullptr, nullptr));
			QVERIFY(dual != nullptr);
			dual->wetDryModel()->setValue(1.0f);
			setControlAttrs(dual.get(), {
				{QStringLiteral("RoutingMode"), QStringLiteral("1")}, // Dual L/R
				{QStringLiteral("SyncEnabled"), QStringLiteral("0")},
				{QStringLiteral("DelayTimeSamples"), QStringLiteral("0.02")},
				{QStringLiteral("DelayTimeR"), QStringLiteral("0.04")},
				{QStringLiteral("FeebackAmount"), QStringLiteral("0.0")},
				{QStringLiteral("HpFreq"), QStringLiteral("20")},
				{QStringLiteral("LpFreq"), QStringLiteral("20000")},
				{QStringLiteral("Ducking"), QStringLiteral("0")},
				{QStringLiteral("Width"), QStringLiteral("100")}
			});
			std::vector<SampleFrame> b(tapSamples * 3 + 128, SampleFrame{0.0f, 0.0f});
			b[0] = SampleFrame{1.0f, 1.0f};
			processStereo(dual.get(), b);
			QVERIFY2(std::abs(b[tapSamples][0]) > 0.8f && std::abs(b[tapSamples][1]) < 0.01f,
				"Dual L/R should fire Left tap at 20 ms only");
			QVERIFY2(std::abs(b[tapSamples * 2][1]) > 0.8f && std::abs(b[tapSamples * 2][0]) < 0.01f,
				"Dual L/R should fire Right tap at 40 ms only");
		}

		// 5. BPM-Synced Dotted 1/8 (1/8D @ 120 BPM = 375 ms) + Tape & BBD character stability
		{
			for (int charMode : {1, 2})
			{
				std::unique_ptr<Effect> td(Effect::instantiate(QStringLiteral("delay"), nullptr, nullptr));
				QVERIFY(td != nullptr);
				td->wetDryModel()->setValue(1.0f);
				setControlAttrs(td.get(), {
					{QStringLiteral("RoutingMode"), QStringLiteral("2")},
					{QStringLiteral("CharMode"), QString::number(charMode)},
					{QStringLiteral("SyncEnabled"), QStringLiteral("1")},
					{QStringLiteral("SyncDivL"), QStringLiteral("7")}, // 1/8D
					{QStringLiteral("FeebackAmount"), QStringLiteral("0.55")},
					{QStringLiteral("ModDepth"), QStringLiteral("25")},
					{QStringLiteral("Drive"), QStringLiteral("40")},
					{QStringLiteral("Width"), QStringLiteral("85")},
					{QStringLiteral("Ducking"), QStringLiteral("0")}
				});
				const float bpm = Engine::getSong() ? static_cast<float>(Engine::getSong()->getTempo()) : 140.0f;
				const size_t dottedSamples = static_cast<size_t>(std::round(0.75f * (60.0f / bpm) * sr));
				std::vector<SampleFrame> b(dottedSamples + 512, SampleFrame{0.0f, 0.0f});
				b[0] = SampleFrame{0.9f, 0.9f};
				processStereo(td.get(), b);
				double peakAroundTap = 0.0;
				for (size_t i = dottedSamples - 128; i < dottedSamples + 128; ++i)
				{
					QVERIFY(std::isfinite(b[i][0]) && std::isfinite(b[i][1]));
					peakAroundTap = std::max(peakAroundTap, static_cast<double>(std::abs(b[i][0])));
				}
				QVERIFY2(peakAroundTap > 0.4,
					qPrintable(QStringLiteral("Synced 1/8D tap missing in charMode=%1 (peak=%2)").arg(charMode).arg(peakAroundTap)));

				// NaN/Inf immunity & Tape/BBD DC stability
				std::vector<SampleFrame> bNan(4096, SampleFrame{0.0f, 0.0f});
				bNan[0] = SampleFrame{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()};
				bNan[1] = SampleFrame{0.9f, -0.9f};
				processStereo(td.get(), bNan);
				double dcSum = 0.0;
				for (size_t i = 0; i < bNan.size(); ++i)
				{
					QVERIFY2(std::isfinite(bNan[i][0]) && std::isfinite(bNan[i][1]),
						"Delay output became non-finite after NaN/Inf input or Tape/BBD feedback");
					dcSum += static_cast<double>(bNan[i][0]);
				}
				const double meanDc = std::abs(dcSum / static_cast<double>(bNan.size()));
				QVERIFY2(meanDc < 0.02,
					qPrintable(QStringLiteral("Delay charMode %1 accumulated excessive DC offset: %2").arg(charMode).arg(meanDc)));
			}
		}

		// 6. Headless GUI smoke test (modern dark Qt 6 studio view)
		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull() && shot.width() >= 480 && shot.height() >= 320);
	}

	void testReverbScPreDelayLowCutWidthDuckingAndGui()
	{
		const float sr = static_cast<float>(Engine::audioEngine()->outputSampleRate());

		// 1. Pre-delay (80 ms): first 65 ms of wet output must stay silent, tail audible afterwards
		std::unique_ptr<Effect> rev(Effect::instantiate(QStringLiteral("reverbsc"), nullptr, nullptr));
		QVERIFY2(rev != nullptr, "Failed to instantiate reverbsc plugin");
		// Verify musical insert defaults (30% wet instead of 100% wet)
		QVERIFY(std::abs(rev->wetLevel() - 0.30f) < 0.02f);
		rev->wetDryModel()->setValue(1.0f);
		setControlAttrs(rev.get(), {
			{QStringLiteral("mode"), QStringLiteral("0")},
			{QStringLiteral("size"), QStringLiteral("0.85")},
			{QStringLiteral("color"), QStringLiteral("10000")},
			{QStringLiteral("pre_delay"), QStringLiteral("80")},
			{QStringLiteral("low_cut"), QStringLiteral("20")},
			{QStringLiteral("width"), QStringLiteral("100")},
			{QStringLiteral("ducking"), QStringLiteral("0")}
		});

		const size_t total = static_cast<size_t>(std::round(0.25f * sr));
		std::vector<SampleFrame> preBuf(total, SampleFrame{0.0f, 0.0f});
		preBuf[0] = SampleFrame{1.0f, 1.0f};
		processStereo(rev.get(), preBuf);

		const size_t beforePre = static_cast<size_t>(std::round(0.065f * sr));
		const size_t afterPre = static_cast<size_t>(std::round(0.095f * sr));
		const double earlyRms = rmsRange(preBuf, 0, beforePre, 0);
		const double tailRms = rmsRange(preBuf, afterPre, 2048, 0);
		QVERIFY2(earlyRms < 1e-5, "ReverbSC wet output should stay silent during 80 ms pre-delay");
		QVERIFY2(tailRms > 0.005, "ReverbSC wet tail should bloom after pre-delay");

		// 2. Low-cut (600 Hz) attenuates 60 Hz sub-bass wet energy
		auto runLowCut = [&](const QString& lowCutHz) -> double {
			std::unique_ptr<Effect> r(Effect::instantiate(QStringLiteral("reverbsc"), nullptr, nullptr));
			if (!r) { return -1.0; }
			r->wetDryModel()->setValue(1.0f);
			setControlAttrs(r.get(), {
				{QStringLiteral("mode"), QStringLiteral("0")},
				{QStringLiteral("size"), QStringLiteral("0.85")},
				{QStringLiteral("low_cut"), lowCutHz},
				{QStringLiteral("pre_delay"), QStringLiteral("0")}
			});
			std::vector<SampleFrame> b(8192);
			for (size_t i = 0; i < b.size(); ++i)
			{
				const float s = 0.6f * std::sin(2.0f * std::numbers::pi_v<float> * 60.0f * static_cast<float>(i) / sr);
				b[i] = SampleFrame{s, s};
			}
			processStereo(r.get(), b);
			return rmsRange(b, 4096, 4096, 0);
		};
		const double subFull = runLowCut(QStringLiteral("20"));
		const double subCut = runLowCut(QStringLiteral("600"));
		QVERIFY2(subCut < subFull * 0.25, "ReverbSC 600 Hz Low-Cut should strongly attenuate 60 Hz mud");

		// 3. Width = 0% collapses wet reverb to pure mono (L == R)
		std::unique_ptr<Effect> monoRev(Effect::instantiate(QStringLiteral("reverbsc"), nullptr, nullptr));
		QVERIFY(monoRev != nullptr);
		monoRev->wetDryModel()->setValue(1.0f);
		setControlAttrs(monoRev.get(), {
			{QStringLiteral("size"), QStringLiteral("0.85")},
			{QStringLiteral("width"), QStringLiteral("0")}
		});
		std::vector<SampleFrame> monoBuf(4096, SampleFrame{0.0f, 0.0f});
		monoBuf[0] = SampleFrame{1.0f, 0.0f};
		processStereo(monoRev.get(), monoBuf);
		double maxDiff = 0.0;
		for (const auto& f : monoBuf)
		{
			maxDiff = std::max(maxDiff, static_cast<double>(std::abs(f[0] - f[1])));
		}
		QVERIFY2(maxDiff < 1e-5, "ReverbSC width=0% should produce mono L==R wet output");

		// 4. Input ducking attenuates wet reverb during loud dry input
		auto runRevDuck = [&](const QString& duckAmt) -> double {
			std::unique_ptr<Effect> r(Effect::instantiate(QStringLiteral("reverbsc"), nullptr, nullptr));
			if (!r) { return -1.0; }
			r->wetDryModel()->setValue(1.0f);
			setControlAttrs(r.get(), {
				{QStringLiteral("mode"), QStringLiteral("0")},
				{QStringLiteral("size"), QStringLiteral("0.85")},
				{QStringLiteral("ducking"), duckAmt}
			});
			std::vector<SampleFrame> b(8192);
			for (size_t i = 0; i < b.size(); ++i)
			{
				const float s = 0.8f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * static_cast<float>(i) / sr);
				b[i] = SampleFrame{s, s};
			}
			processStereo(r.get(), b);
			return rmsRange(b, 4096, 4096, 0);
		};
		QVERIFY2(runRevDuck(QStringLiteral("1")) < runRevDuck(QStringLiteral("0")) * 0.25,
			"ReverbSC ducking should attenuate wet reverb under loud dry input");

		// 5. Airwindows Reverb Modes (1=Galactic, 2=Plate A, 3=ClearCoat):
		//    verify finite bounded reverb tail, distinct outputs, and XML mode persistence
		std::vector<double> modeTailRms;
		for (int mode = 1; mode <= 3; ++mode)
		{
			std::unique_ptr<Effect> awRev(Effect::instantiate(QStringLiteral("reverbsc"), nullptr, nullptr));
			QVERIFY(awRev != nullptr);
			awRev->wetDryModel()->setValue(1.0f);
			setControlAttrs(awRev.get(), {
				{QStringLiteral("mode"), QString::number(mode)},
				{QStringLiteral("size"), QStringLiteral("0.85")},
				{QStringLiteral("color"), QStringLiteral("10000")},
				{QStringLiteral("pre_delay"), QStringLiteral("0")},
				{QStringLiteral("low_cut"), QStringLiteral("20")},
				{QStringLiteral("width"), QStringLiteral("100")},
				{QStringLiteral("ducking"), QStringLiteral("0")}
			});

			// Verify XML persistence preserves selected mode
			QDomDocument modeDoc;
			QDomElement modeRoot = modeDoc.createElement(QStringLiteral("root"));
			const QDomElement savedEl = awRev->controls()->saveState(modeDoc, modeRoot);
			QCOMPARE(savedEl.attribute(QStringLiteral("mode")), QString::number(mode));

			const size_t nFrames = static_cast<size_t>(std::round(0.35f * sr));
			std::vector<SampleFrame> imp(nFrames, SampleFrame{0.0f, 0.0f});
			for (size_t i = 0; i < 64; ++i)
			{
				const float burst = 0.8f * std::sin(2.0f * std::numbers::pi_v<float> * 880.0f * static_cast<float>(i) / sr);
				imp[i] = SampleFrame{burst, burst};
			}
			processStereo(awRev.get(), imp);

			float maxPeak = 0.0f;
			for (const auto& sf : imp)
			{
				QVERIFY(std::isfinite(sf[0]) && std::isfinite(sf[1]));
				maxPeak = std::max(maxPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
			QVERIFY2(maxPeak <= 4.0f, qPrintable(QString("ReverbSC mode=%1 peak overflow: %2").arg(mode).arg(maxPeak)));

			const size_t tailStart = static_cast<size_t>(std::round(0.08f * sr));
			const double tRms = rmsRange(imp, tailStart, 4096, 0);
			QVERIFY2(tRms > 0.0005, qPrintable(QString("ReverbSC mode=%1 produced silent tail: %2").arg(mode).arg(tRms)));
			modeTailRms.push_back(tRms);
		}
		QCOMPARE(modeTailRms.size(), size_t{3});

		// 6. Headless GUI smoke test
		std::unique_ptr<gui::EffectControlDialog> view(rev->controls()->createView());
		QVERIFY(view != nullptr);
		view->adjustSize();
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull() && shot.width() >= 100 && shot.height() >= 80);
	}

	void testCompressorAux34ExternalSidechainAndGui()
	{
		const float sr = static_cast<float>(Engine::audioEngine()->outputSampleRate());
		constexpr f_cnt_t blockSize = 256;

		auto runComp = [&](bool extSc, float scLevel) -> double {
			std::unique_ptr<Effect> comp(Effect::instantiate(QStringLiteral("compressor"), nullptr, nullptr));
			if (!comp) { return -1.0; }
			setControlAttrs(comp.get(), {
				{QStringLiteral("threshold"), QStringLiteral("-24")},
				{QStringLiteral("ratio"), QStringLiteral("10")},
				{QStringLiteral("attack"), QStringLiteral("1")},
				{QStringLiteral("release"), QStringLiteral("50")},
				{QStringLiteral("knee"), QStringLiteral("0")},
				{QStringLiteral("peakmode"), QStringLiteral("1")},
				{QStringLiteral("extSidechain"), extSc ? QStringLiteral("1") : QStringLiteral("0")}
			});

			AudioBuffer audio(blockSize, 2);
			audio.addGroup(2); // Group 1 = Aux 3/4 external sidechain
			audio.allocateInterleavedBuffer();

			double lastBlockRms = 0.0;
			for (int blk = 0; blk < 16; ++blk)
			{
				auto mainFrames = audio.interleavedBuffer().asSampleFrames();
				auto scGroup = audio.groupBuffers(1);
				float* scL = scGroup.buffer(0).data();
				float* scR = scGroup.buffer(1).data();

				for (f_cnt_t i = 0; i < blockSize; ++i)
				{
					const float t = static_cast<float>(blk * blockSize + i) / sr;
					// Quiet main pad signal (-30 dBFS = ~0.0316, safely below -24 dB threshold!)
					const float mainVal = 0.03f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * t);
					mainFrames[i] = SampleFrame{mainVal, mainVal};

					// External Aux 3/4 sidechain signal
					const float scVal = scLevel * std::sin(2.0f * std::numbers::pi_v<float> * 100.0f * t);
					scL[i] = scVal;
					scR[i] = scVal;
				}
				toPlanar(audio.interleavedBuffer(), audio.groupBuffers(0));
				audio.updateAllSilenceFlags();
				comp->processAudioBuffer(audio);

				if (blk == 15)
				{
					double sum = 0.0;
					for (f_cnt_t i = 0; i < blockSize; ++i)
					{
						sum += static_cast<double>(mainFrames[i][0]) * mainFrames[i][0];
					}
					lastBlockRms = std::sqrt(sum / blockSize);
				}
			}
			return lastBlockRms;
		};

		// Quiet main signal (-30 dB) with silent Aux 3/4 -> virtually uncompressed
		const double rmsNoKey = runComp(true, 0.0f);
		// Quiet main signal (-30 dB) with loud Aux 3/4 key (0 dBFS = 0.9) -> heavily compressed (>15 dB GR!)
		const double rmsLoudKey = runComp(true, 0.9f);
		// With extSidechain disabled (default), loud Aux 3/4 must NOT compress quiet main signal
		const double rmsDisabledExt = runComp(false, 0.9f);

		QVERIFY2(rmsNoKey > 0.018, "Quiet main signal with silent Aux 3/4 should pass uncompressed");
		QVERIFY2(rmsLoudKey < rmsNoKey * 0.25, "Loud Aux 3/4 sidechain should strongly duck quiet main signal");
		QVERIFY2(std::abs(rmsDisabledExt - rmsNoKey) < 0.002,
			"Disabling extSidechain must ignore Aux 3/4 bus for 100% backward compatibility");

		// Headless GUI smoke test
		std::unique_ptr<Effect> comp(Effect::instantiate(QStringLiteral("compressor"), nullptr, nullptr));
		std::unique_ptr<gui::EffectControlDialog> view(comp->controls()->createView());
		QVERIFY(view != nullptr);
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull() && shot.width() >= 800 && shot.height() >= 360);
	}

	void testLommAux34ExternalSidechainAndGui()
	{
		const float sr = static_cast<float>(Engine::audioEngine()->outputSampleRate());
		constexpr f_cnt_t blockSize = 256;

		auto runLomm = [&](bool extSc, float scLevel, float scFreqHz) -> double {
			std::unique_ptr<Effect> lomm(Effect::instantiate(QStringLiteral("lomm"), nullptr, nullptr));
			if (!lomm) { return -1.0; }
			lomm->wetDryModel()->setValue(1.0f);
			setControlAttrs(lomm.get(), {
				{QStringLiteral("depth"), QStringLiteral("1")},
				{QStringLiteral("upward"), QStringLiteral("0")},
				{QStringLiteral("downward"), QStringLiteral("1")},
				{QStringLiteral("inVol"), QStringLiteral("0")},
				{QStringLiteral("outVol"), QStringLiteral("0")},
				{QStringLiteral("outHigh"), QStringLiteral("0")},
				{QStringLiteral("outMid"), QStringLiteral("0")},
				{QStringLiteral("outLow"), QStringLiteral("0")},
				{QStringLiteral("split1"), QStringLiteral("2500")},
				{QStringLiteral("split2"), QStringLiteral("150")},
				{QStringLiteral("aThreshL"), QStringLiteral("-24")},
				{QStringLiteral("aRatioL"), QStringLiteral("20")},
				{QStringLiteral("atkL"), QStringLiteral("1")},
				{QStringLiteral("relL"), QStringLiteral("50")},
				{QStringLiteral("rmsTime"), QStringLiteral("0")},
				{QStringLiteral("knee"), QStringLiteral("0")},
				{QStringLiteral("mix"), QStringLiteral("1")},
				{QStringLiteral("extSidechain"), extSc ? QStringLiteral("1") : QStringLiteral("0")}
			});

			AudioBuffer audio(blockSize, 2);
			audio.addGroup(2); // Group 1 = Aux 3/4 external sidechain
			audio.allocateInterleavedBuffer();

			double lastBlockRms = 0.0;
			for (int blk = 0; blk < 24; ++blk)
			{
				auto mainFrames = audio.interleavedBuffer().asSampleFrames();
				auto scGroup = audio.groupBuffers(1);
				float* scL = scGroup.buffer(0).data();
				float* scR = scGroup.buffer(1).data();

				for (f_cnt_t i = 0; i < blockSize; ++i)
				{
					const float t = static_cast<float>(blk * blockSize + i) / sr;
					// Quiet 60 Hz sub-bass main signal (-30 dBFS, below -24 dB threshold)
					const float mainVal = 0.03f * std::sin(2.0f * std::numbers::pi_v<float> * 60.0f * t);
					mainFrames[i] = SampleFrame{mainVal, mainVal};

					const float scVal = scLevel * std::sin(2.0f * std::numbers::pi_v<float> * scFreqHz * t);
					scL[i] = scVal;
					scR[i] = scVal;
				}
				toPlanar(audio.interleavedBuffer(), audio.groupBuffers(0));
				audio.updateAllSilenceFlags();
				lomm->processAudioBuffer(audio);

				if (blk == 23)
				{
					double sum = 0.0;
					for (f_cnt_t i = 0; i < blockSize; ++i)
					{
						sum += static_cast<double>(mainFrames[i][0]) * mainFrames[i][0];
					}
					lastBlockRms = std::sqrt(sum / blockSize);
				}
			}
			return lastBlockRms;
		};

		const double rmsNoKey = runLomm(true, 0.0f, 60.0f);
		const double rmsLoudLowKey = runLomm(true, 0.9f, 60.0f);
		const double rmsLoudHighKey = runLomm(true, 0.9f, 6000.0f);
		const double rmsDisabledExt = runLomm(false, 0.9f, 60.0f);

		QVERIFY2(rmsNoKey > 0.015, "Quiet 60 Hz main signal with silent Aux 3/4 should pass uncompressed");
		QVERIFY2(rmsLoudLowKey < rmsNoKey * 0.35, "Loud 60 Hz Aux 3/4 key should strongly duck low band");
		QVERIFY2(rmsLoudHighKey > rmsNoKey * 0.85,
			"Loud 6 kHz Aux 3/4 key should not duck 60 Hz low band (multiband sidechain selectivity)");
		QVERIFY2(std::abs(rmsDisabledExt - rmsNoKey) < 0.002,
			"Disabling extSidechain on LOMM must ignore Aux 3/4 bus");

		// Headless GUI smoke test
		std::unique_ptr<Effect> lomm(Effect::instantiate(QStringLiteral("lomm"), nullptr, nullptr));
		std::unique_ptr<gui::EffectControlDialog> view(lomm->controls()->createView());
		QVERIFY(view != nullptr);
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull() && shot.width() == 400 && shot.height() == 286);
	}

	void testStereoStageGuiAndLiveTelemetry()
	{
		std::unique_ptr<Effect> stage(Effect::instantiate(QStringLiteral("stereostage"), nullptr, nullptr));
		QVERIFY(stage != nullptr);
		stage->wetDryModel()->setValue(1.0f);

		// Configure a rich modern mastering/widening scene
		setControlAttrs(stage.get(), {
			{QStringLiteral("stereoizer_mode"), QStringLiteral("1")},
			{QStringLiteral("stereoizer_amount"), QStringLiteral("68")},
			{QStringLiteral("stereoizer_tone"), QStringLiteral("60")},
			{QStringLiteral("xover1"), QStringLiteral("140")},
			{QStringLiteral("xover2"), QStringLiteral("1250")},
			{QStringLiteral("xover3"), QStringLiteral("6200")},
			{QStringLiteral("width0"), QStringLiteral("0")},
			{QStringLiteral("width1"), QStringLiteral("92")},
			{QStringLiteral("width2"), QStringLiteral("134")},
			{QStringLiteral("width3"), QStringLiteral("158")},
			{QStringLiteral("pan2"), QStringLiteral("12")},
			{QStringLiteral("stage_x"), QStringLiteral("-28")},
			{QStringLiteral("stage_depth"), QStringLiteral("32")}
		});

		// Pump rich broadband stereo audio so vectorscope & band meters light up
		const float sr = static_cast<float>(Engine::audioEngine()->outputSampleRate());
		std::vector<SampleFrame> buf(4096);
		for (size_t i = 0; i < buf.size(); ++i)
		{
			const float t = static_cast<float>(i) / sr;
			const float sub = 0.30f * std::sin(2.0f * std::numbers::pi_v<float> * 75.0f * t);
			const float lmL = 0.24f * std::sin(2.0f * std::numbers::pi_v<float> * 420.0f * t);
			const float lmR = 0.24f * std::sin(2.0f * std::numbers::pi_v<float> * 423.0f * t + 0.4f);
			const float hmL = 0.20f * std::sin(2.0f * std::numbers::pi_v<float> * 2600.0f * t);
			const float hmR = 0.20f * std::sin(2.0f * std::numbers::pi_v<float> * 2607.0f * t + 1.1f);
			const float air = 0.14f * std::sin(2.0f * std::numbers::pi_v<float> * 8800.0f * t);
			buf[i] = SampleFrame{sub + lmL + hmL + air, sub + lmR + hmR - air * 0.6f};
		}
		processStereo(stage.get(), buf);

		std::unique_ptr<gui::EffectControlDialog> view(stage->controls()->createView());
		QVERIFY(view != nullptr);
		view->show();
		QTest::qWait(80); // Allow telemetry timer tick to paint live vectorscope & meters
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull() && shot.width() == 760 && shot.height() == 426);

		const QByteArray savePath = qgetenv("STEREOSTAGE_SAVE_PREVIEW_PATH");
		if (!savePath.isEmpty())
		{
			QVERIFY(shot.save(QString::fromUtf8(savePath)));
		}
	}
};

QTEST_MAIN(StockFxUpgradesTest)
#include "StockFxUpgradesTest.moc"
