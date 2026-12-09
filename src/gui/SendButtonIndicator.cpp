#include "SendButtonIndicator.h"

#include <QAction>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>

#include "Engine.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerView.h"

namespace lmms::gui
{

SendButtonIndicator::SendButtonIndicator(QWidget* parent, MixerChannelView* owner, MixerView* mv) :
	QLabel(parent),
	m_parent(owner),
	m_mv(mv)
{
	// Tint a distinct amber indicator pixmap for sidechain-only (Aux 3/4) sends
	m_qpmSidechain = m_qpmOn;
	if (!m_qpmSidechain.isNull())
	{
		QPainter p(&m_qpmSidechain);
		p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
		p.fillRect(m_qpmSidechain.rect(), QColor(255, 176, 32, 165));
	}

	// don't do any initializing yet, because the MixerView and MixerChannelView
	// that were passed to this constructor are not done with their constructors
	// yet.
	setPixmap(m_qpmOff);
}

void SendButtonIndicator::mousePressEvent(QMouseEvent* e)
{
	Mixer* mix = Engine::mixer();
	const int from = m_mv->currentMixerChannel()->channelIndex();
	const int to = m_parent->channelIndex();

	if (e->button() == Qt::RightButton)
	{
		MixerRoute* route = mix->channelSendRoute(from, to);
		QMenu menu(this);

		QAction* mainAct = menu.addAction(tr("Send audio (Main)"));
		mainAct->setCheckable(true);
		mainAct->setChecked(route != nullptr && !route->isSidechain());

		QAction* scAct = menu.addAction(tr("Sidechain only (Aux 3/4)"));
		scAct->setCheckable(true);
		scAct->setChecked(route != nullptr && route->isSidechain());

		QAction* removeAct = nullptr;
		if (route != nullptr)
		{
			menu.addSeparator();
			removeAct = menu.addAction(tr("Remove send"));
		}

		QAction* chosen = menu.exec(e->globalPosition().toPoint());
		if (!chosen) { return; }

		if (chosen == mainAct)
		{
			const float amt = route ? route->amount()->value() : 1.0f;
			mix->createChannelSend(from, to, amt, false);
		}
		else if (chosen == scAct)
		{
			const float amt = route ? route->amount()->value() : 1.0f;
			mix->createChannelSend(from, to, amt, true);
		}
		else if (chosen == removeAct)
		{
			mix->deleteChannelSend(from, to);
		}

		m_mv->updateMixerChannel(to);
		updateLightStatus();
		return;
	}

	FloatModel* sendModel = mix->channelSendModel(from, to);
	if (sendModel == nullptr)
	{
		// not sending. create a mixer send.
		mix->createChannelSend(from, to);
	}
	else
	{
		// sending. delete the mixer send.
		mix->deleteChannelSend(from, to);
	}

	m_mv->updateMixerChannel(m_parent->channelIndex());
	updateLightStatus();
}

FloatModel* SendButtonIndicator::getSendModel()
{
	Mixer* mix = Engine::mixer();
	return mix->channelSendModel(m_mv->currentMixerChannel()->channelIndex(), m_parent->channelIndex());
}

MixerRoute* SendButtonIndicator::getSendRoute()
{
	Mixer* mix = Engine::mixer();
	return mix->channelSendRoute(m_mv->currentMixerChannel()->channelIndex(), m_parent->channelIndex());
}

void SendButtonIndicator::updateLightStatus()
{
	MixerRoute* route = getSendRoute();
	if (!route)
	{
		setPixmap(m_qpmOff);
		setToolTip(tr("Left-click to send audio; right-click for Sidechain (Aux 3/4)"));
	}
	else if (route->isSidechain())
	{
		setPixmap(m_qpmSidechain);
		setToolTip(tr("Sidechain send (Aux 3/4) — right-click to switch to Main or remove"));
	}
	else
	{
		setPixmap(m_qpmOn);
		setToolTip(tr("Main audio send — right-click to switch to Sidechain (Aux 3/4)"));
	}
}


} // namespace lmms::gui
