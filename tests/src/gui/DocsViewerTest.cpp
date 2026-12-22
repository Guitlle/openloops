/*
 * DocsViewerTest.cpp - Unit tests for DocsViewerPanel & StudioHelp
 */

#include <QLabel>
#include <QTest>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include "DocsViewerPanel.h"
#include "StudioHelp.h"

using namespace lmms::gui;

class DocsViewerTest : public QObject
{
	Q_OBJECT
private slots:
	void loadsBundledDocsAndNavigatesAnchors()
	{
		DocsViewerPanel panel;
		QVERIFY2(panel.topicCount() >= 6,
			qPrintable(QStringLiteral("Expected >= 6 bundled doc topics, found %1").arg(panel.topicCount())));

		QVERIFY(panel.openTopic(QStringLiteral("waveforge#mod-matrix")));
		QCOMPARE(panel.currentTopicId(), QStringLiteral("waveforge"));

		QVERIFY(panel.openTopic(QStringLiteral("live-coding#counterpoint")));
		QCOMPARE(panel.currentTopicId(), QStringLiteral("live-coding"));

		QVERIFY(panel.openTopic(QStringLiteral("plugins#drumrack")));
		QCOMPARE(panel.currentTopicId(), QStringLiteral("plugins"));

		QVERIFY(panel.openTopic(QStringLiteral("plugins#ps1-spu")));
		QCOMPARE(panel.currentTopicId(), QStringLiteral("plugins"));

		QVERIFY(panel.openTopic(QStringLiteral("workflows#loopdeck")));
		QCOMPARE(panel.currentTopicId(), QStringLiteral("workflows"));

		// Search filters topics accurately
		QVERIFY(panel.searchDocs(QStringLiteral("Contrapunto")) >= 1);
		QVERIFY(panel.searchDocs(QStringLiteral("LFO1 R")) >= 1);
		QVERIFY(panel.searchDocs(QStringLiteral("")) >= 6);

		// Optional screenshot capture for visual verification
		const QString shotPath = qEnvironmentVariable("OPENLOOPS_DOCS_SHOT");
		if (!shotPath.isEmpty())
		{
			panel.openTopic(QStringLiteral("live-coding#operators"));
			panel.resize(920, 560);
			panel.show();
			QTest::qWait(40);
			QVERIFY(panel.grab().save(shotPath));
		}
	}

	void studioHelpTooltipHierarchyAndButtonRouting()
	{
		QWidget parent;
		auto* child = new QWidget(&parent);
		StudioHelp::setDocTopic(&parent, QStringLiteral("waveforge"));
		QCOMPARE(StudioHelp::docTopicForWidget(child), QStringLiteral("waveforge"));

		StudioHelp::setTooltip(child, QStringLiteral("Filter Cutoff"),
			QStringLiteral("Controls brightness."), QStringLiteral("Tip: modulate with Env 2"),
			QStringLiteral("waveforge#filter"));
		QCOMPARE(StudioHelp::docTopicForWidget(child), QStringLiteral("waveforge#filter"));
		QVERIFY(child->toolTip().contains(QStringLiteral("Filter Cutoff")));
		QVERIFY(child->toolTip().contains(QStringLiteral("Press F1 for guide")));

		QString openedTopic;
		StudioHelp::setDocsOpener([&](const QString& t) { openedTopic = t; });
		auto* helpBtn = StudioHelp::makeHelpButton(QStringLiteral("live-coding#operators"), QString(), &parent);
		helpBtn->click();
		QCOMPARE(openedTopic, QStringLiteral("live-coding#operators"));
		StudioHelp::setDocsOpener({});

		const QString tipShot = qEnvironmentVariable("OPENLOOPS_TOOLTIP_SHOT");
		if (!tipShot.isEmpty())
		{
			QWidget board;
			board.setStyleSheet(QStringLiteral("background:#0F131B;"));
			auto* lay = new QVBoxLayout(&board);
			lay->setContentsMargins(16, 16, 16, 16);
			lay->setSpacing(12);

			auto addCard = [&](const QString& html) {
				auto* lbl = new QLabel(html, &board);
				lbl->setWordWrap(true);
				lbl->setStyleSheet(QStringLiteral(
					"QLabel { background:#182030; border:1px solid #38BDF8; border-radius:7px;"
					" padding:9px 12px; font-family:Inter, 'Segoe UI', sans-serif; font-size:12px; }"));
				lay->addWidget(lbl);
			};

			addCard(StudioHelp::formatTooltip(
				QStringLiteral("Phase Randomness (PH-RND)"),
				QStringLiteral("Randomizes waveform start phase on each note. Keep at 0% for tight, punchy Psytrance/808 basses; raise to 100% for lush pads and supersaws."),
				QStringLiteral("Tip: Try 0% on Bass presets and 100% on Supersaw / Pad presets."),
				QStringLiteral("waveforge#oscillators")));
			addCard(StudioHelp::formatTooltip(
				QStringLiteral("Filter Key Tracking (KEYTRK)"),
				QStringLiteral("Shifts the filter cutoff to follow the MIDI note you play, pivoted around C4. At 100%, cutoff doubles every octave (ideal for pitched noise & Comb melodies)."),
				QString(), QStringLiteral("waveforge#filter")));
			addCard(StudioHelp::formatTooltip(
				QStringLiteral("Live-Code Mini-Notation (</>)"),
				QStringLiteral("Drums: bd sd cp ch oh ... | Voices/Counterpoint: voice1 | voice2 | Melody: 0 2 4 <7 5> [subdiv] (0,2,4) chord ~ rest _ hold *N /N ? prob x(k,n) Euclid"),
				QStringLiteral("Enter/Ctrl+Enter eval · Esc revert · Ctrl+M mute · Ctrl+Shift+M hush all"),
				QStringLiteral("live-coding#operators")));

			board.resize(480, 440);
			board.show();
			QTest::qWait(40);
			QVERIFY(board.grab().save(tipShot));
		}
	}
};

QTEST_MAIN(DocsViewerTest)
#include "DocsViewerTest.moc"
