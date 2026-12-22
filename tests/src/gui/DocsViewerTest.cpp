/*
 * DocsViewerTest.cpp - Unit tests for DocsViewerPanel & StudioHelp
 */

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
	}
};

QTEST_MAIN(DocsViewerTest)
#include "DocsViewerTest.moc"
