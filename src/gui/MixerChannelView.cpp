/*
 * MixerChannelView.h - the mixer channel view
 *
 * Copyright (c) 2022 saker <sakertooth@gmail.com>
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

#include "MixerChannelView.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QFont>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>

#include "AudioEngine.h"
#include "AutomatableButton.h"
#include "CaptionMenu.h"
#include "ColorChooser.h"
#include "ConfigManager.h"
#include "EffectRackView.h"
#include "Fader.h"
#include "FontHelper.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "LcdWidget.h"
#include "lmms_math.h"
#include "Mixer.h"
#include "MixerView.h"
#include "PeakIndicator.h"
#include "SendButtonIndicator.h"
#include "Song.h"

namespace lmms::gui {

class MixerChannelView::ChannelMeterFaderWidget : public QWidget
{
public:
	ChannelMeterFaderWidget(FloatModel* volumeModel, BoolModel* muteModel, QWidget* parent = nullptr)
		: QWidget(parent)
		, m_volumeModel(volumeModel)
		, m_muteModel(muteModel)
	{
		setMinimumHeight(56);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
		setCursor(Qt::PointingHandCursor);
		setToolTip(tr("Channel Volume Fader — drag to adjust, scroll to nudge, Ctrl+click or double-click for 100% (0 dB), right-click for automation"));

		if (m_volumeModel)
		{
			connect(m_volumeModel, &FloatModel::dataChanged, this, [this]() { update(); });
		}
		if (m_muteModel)
		{
			connect(m_muteModel, &BoolModel::dataChanged, this, [this]() { update(); });
		}
	}

	std::function<void()> onStripClicked;
	std::function<void(const QPoint&)> onContextMenuRequested;

	void setLevels(float l, float r)
	{
		const float cl = std::clamp(l, 0.0f, 1.25f);
		const float cr = std::clamp(r, 0.0f, 1.25f);
		if (std::abs(cl - m_left) > 0.004f || std::abs(cr - m_right) > 0.004f)
		{
			m_left = cl;
			m_right = cr;
			update();
		}
	}

	void setAccentColor(const QColor& col)
	{
		if (m_accentColor != col)
		{
			m_accentColor = col;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRect r = rect().adjusted(2, 2, -2, -2);
		p.fillRect(r, QColor(QStringLiteral("#0B111E")));
		p.setPen(QColor(QStringLiteral("#233044")));
		p.drawRect(r);

		const bool muted = m_muteModel && m_muteModel->value();
		const float val = m_volumeModel ? m_volumeModel->value() : 1.0f;

		const int trackTop = r.top() + kCapHalfH + 2;
		const int trackBottom = r.bottom() - kCapHalfH - 2;
		const int trackH = std::max(10, trackBottom - trackTop);

		// Stereo peak meter bars behind the fader
		const int barW = std::max(5, (r.width() - 18) / 2);
		const int centerX = r.center().x();
		const int xL = centerX - barW - 2;
		const int xR = centerX + 2;

		auto drawBar = [&](int x, float peak) {
			const int innerH = std::max(4, r.height() - 6);
			p.fillRect(QRect(x, r.top() + 3, barW, innerH), QColor(QStringLiteral("#131C2E")));
			const float db = peak > 1e-5f ? 20.0f * std::log10(peak) : -60.0f;
			const float norm = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
			const int fillH = static_cast<int>(std::lround(norm * static_cast<float>(innerH)));
			if (fillH > 0)
			{
				QLinearGradient grad(x, r.bottom() - 3, x, r.top() + 3);
				if (muted)
				{
					grad.setColorAt(0.0, QColor(QStringLiteral("#334155")));
					grad.setColorAt(1.0, QColor(QStringLiteral("#64748B")));
				}
				else
				{
					grad.setColorAt(0.0, QColor(QStringLiteral("#10B981")));
					grad.setColorAt(0.72, QColor(QStringLiteral("#34D399")));
					grad.setColorAt(0.88, QColor(QStringLiteral("#F59E0B")));
					grad.setColorAt(1.0, QColor(QStringLiteral("#EF4444")));
				}
				p.fillRect(QRect(x, r.bottom() - 3 - fillH, barW, fillH), grad);
			}
			if (!muted && peak >= 0.99f)
			{
				p.fillRect(QRect(x, r.top() + 3, barW, 3), QColor(QStringLiteral("#EF4444")));
			}
		};

		drawBar(xL, m_left);
		drawBar(xR, m_right);

		// Scale ticks (200% / +6dB, 100% / 0dB unity, 50% / -6dB, 25% / -12dB)
		static constexpr float kTickVals[] = {2.0f, 1.0f, 0.5f, 0.25f};
		for (float tv : kTickVals)
		{
			const int ty = valueToY(tv, trackTop, trackH);
			const bool isUnity = (std::abs(tv - 1.0f) < 0.01f);
			p.setPen(QPen(isUnity ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#475569")), isUnity ? 1.4 : 1.0));
			p.drawLine(r.left() + 2, ty, r.left() + (isUnity ? 7 : 5), ty);
			p.drawLine(r.right() - (isUnity ? 7 : 5), ty, r.right() - 2, ty);
		}

		// Center fader groove
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(QStringLiteral("#060A12")));
		p.drawRoundedRect(QRectF(centerX - 1.5, trackTop, 3.0, trackH), 1.5, 1.5);

		// Draggable studio fader cap
		const int capY = valueToY(val, trackTop, trackH);
		const int capW = std::max(22, r.width() - 12);
		const QRectF capRect(centerX - capW * 0.5, capY - kCapHalfH, capW, kCapHalfH * 2.0);

		QLinearGradient capGrad(capRect.topLeft(), capRect.bottomLeft());
		capGrad.setColorAt(0.0, QColor(m_dragging ? QStringLiteral("#475569") : QStringLiteral("#334155")));
		capGrad.setColorAt(0.48, QColor(QStringLiteral("#1E293B")));
		capGrad.setColorAt(1.0, QColor(QStringLiteral("#0F172A")));
		p.setBrush(capGrad);
		p.setPen(QPen(muted
			? QColor(QStringLiteral("#64748B"))
			: (m_dragging ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#64748B"))), 1.1));
		p.drawRoundedRect(capRect, 3.0, 3.0);

		const QColor lineCol = muted
			? QColor(QStringLiteral("#94A3B8"))
			: (val > 1.01f ? QColor(QStringLiteral("#F59E0B"))
				: (m_accentColor.isValid() ? m_accentColor : QColor(QStringLiteral("#22D3EE"))));
		p.setPen(QPen(lineCol, 2.0));
		p.drawLine(QPointF(capRect.left() + 3.0, capY), QPointF(capRect.right() - 3.0, capY));
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		if (onStripClicked) { onStripClicked(); }
		if (event->button() == Qt::LeftButton)
		{
			if (event->modifiers() & Qt::ControlModifier)
			{
				applyValue(1.0f);
				event->accept();
				return;
			}
			m_dragging = true;
			applyValue(yToValue(event->position().y()));
			update();
			event->accept();
			return;
		}
		if (event->button() == Qt::RightButton && onContextMenuRequested)
		{
			onContextMenuRequested(event->globalPosition().toPoint());
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (m_dragging)
		{
			applyValue(yToValue(event->position().y()));
			event->accept();
			return;
		}
		QWidget::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton && m_dragging)
		{
			m_dragging = false;
			update();
			event->accept();
			return;
		}
		QWidget::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			applyValue(1.0f);
			event->accept();
			return;
		}
		QWidget::mouseDoubleClickEvent(event);
	}

	void wheelEvent(QWheelEvent* event) override
	{
		if (!m_volumeModel) { return; }
		const float step = (event->modifiers() & Qt::ShiftModifier) ? 0.01f : 0.05f;
		const float delta = (event->angleDelta().y() > 0) ? step : -step;
		applyValue(m_volumeModel->value() + delta);
		event->accept();
	}

private:
	static constexpr int kCapHalfH = 7;

	float valueToNorm(float v) const noexcept
	{
		const float minV = m_volumeModel ? m_volumeModel->minValue() : 0.0f;
		const float maxV = m_volumeModel ? m_volumeModel->maxValue() : 2.0f;
		if (maxV <= minV) { return 0.5f; }
		return std::clamp((v - minV) / (maxV - minV), 0.0f, 1.0f);
	}

	int valueToY(float v, int trackTop, int trackH) const noexcept
	{
		const float norm = valueToNorm(v);
		return trackTop + static_cast<int>(std::lround((1.0f - norm) * static_cast<float>(trackH)));
	}

	float yToValue(qreal y) const noexcept
	{
		const QRect r = rect().adjusted(2, 2, -2, -2);
		const int trackTop = r.top() + kCapHalfH + 2;
		const int trackBottom = r.bottom() - kCapHalfH - 2;
		const int trackH = std::max(10, trackBottom - trackTop);
		const float norm = std::clamp(1.0f - static_cast<float>(y - trackTop) / static_cast<float>(trackH), 0.0f, 1.0f);
		const float minV = m_volumeModel ? m_volumeModel->minValue() : 0.0f;
		const float maxV = m_volumeModel ? m_volumeModel->maxValue() : 2.0f;
		return minV + norm * (maxV - minV);
	}

	void applyValue(float v)
	{
		if (!m_volumeModel) { return; }
		const float clamped = std::clamp(v, m_volumeModel->minValue(), m_volumeModel->maxValue());
		m_volumeModel->setValue(clamped);
		update();
	}

	FloatModel* m_volumeModel = nullptr;
	BoolModel* m_muteModel = nullptr;
	QColor m_accentColor;
	float m_left = 0.0f;
	float m_right = 0.0f;
	bool m_dragging = false;
};

MixerChannelView::MixerChannelView(QWidget* parent, MixerView* mixerView, int channelIndex)
	: QWidget(parent)
	, m_mixerView(mixerView)
	, m_channelIndex(channelIndex)
{
	setFixedWidth(channelIndex == 0 ? 84 : 78);
	setMinimumHeight(200);
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);

	const auto mixerChannel = Engine::mixer()->mixerChannel(channelIndex);
	const auto mixerName = mixerChannel->m_name;
	setToolTip(mixerName);

	// 1. Compact Header Row: Channel index badge + inline editable name (no rotated sideways text!)
	m_channelNumLabel = new QLabel(this);
	m_channelNumLabel->setAlignment(Qt::AlignCenter);
	m_channelNumLabel->setFixedSize(18, 18);
	updateChannelNumberBadge();

	m_renameLineEdit = new QLineEdit{mixerName, this};
	m_renameLineEdit->setReadOnly(true);
	m_renameLineEdit->setFrame(false);
	m_renameLineEdit->setFixedHeight(18);
	m_renameLineEdit->setStyleSheet(QStringLiteral(
		"QLineEdit { background: transparent; color: #E2E8F0; font-size: 10px; font-weight: 700; padding: 0 2px; border: none; }"
		"QLineEdit:!read-only { background: #0B111E; border: 1px solid #38BDF8; border-radius: 3px; color: #FFFFFF; }"));
	m_renameLineEdit->installEventFilter(this);

	auto* headerRow = new QHBoxLayout();
	headerRow->setContentsMargins(0, 0, 0, 0);
	headerRow->setSpacing(3);
	headerRow->addWidget(m_channelNumLabel, 0);
	headerRow->addWidget(m_renameLineEdit, 1);

	// 2. Compact Routing / Send Strip (side-by-side so hidden send knob never creates a giant vertical blank gap!)
	auto receiveArrowContainer = new QWidget{this};
	auto receiveArrowLayout = new QVBoxLayout{receiveArrowContainer};
	m_receiveArrow = new QLabel{receiveArrowContainer};
	m_receiveArrow->setPixmap(embed::getIconPixmap("receive_bg_arrow"));
	receiveArrowLayout->setContentsMargins(0, 0, 0, 0);
	receiveArrowLayout->setSpacing(0);
	receiveArrowLayout->addWidget(m_receiveArrow, 0, Qt::AlignCenter);

	auto sendButtonContainer = new QWidget{this};
	auto sendButtonLayout = new QVBoxLayout{sendButtonContainer};
	m_sendButton = new SendButtonIndicator{sendButtonContainer, this, mixerView};
	sendButtonLayout->setContentsMargins(0, 0, 0, 0);
	sendButtonLayout->setSpacing(0);
	sendButtonLayout->addWidget(m_sendButton, 0, Qt::AlignCenter);

	m_receiveArrowOrSendButton = new QStackedWidget{this};
	m_receiveArrowStackedIndex = m_receiveArrowOrSendButton->addWidget(receiveArrowContainer);
	m_sendButtonStackedIndex = m_receiveArrowOrSendButton->addWidget(sendButtonContainer);
	m_receiveArrowOrSendButton->setFixedHeight(20);

	m_sendKnob = new Knob{KnobType::Small17, this, tr("Channel send amount")};
	m_sendArrow = new QLabel{this};
	m_sendArrow->hide();

	auto* sendRow = new QHBoxLayout();
	sendRow->setContentsMargins(0, 0, 0, 0);
	sendRow->setSpacing(2);
	sendRow->addWidget(m_receiveArrowOrSendButton, 0, Qt::AlignVCenter);
	sendRow->addWidget(m_sendKnob, 0, Qt::AlignVCenter);
	sendRow->addStretch(1);

	// 3. Responsive Studio Stereo Meter + Fader (synced with hidden legacy Fader for peak/keyboard/automation compat)
	m_fader = new Fader{&mixerChannel->m_volumeModel, tr("Fader %1").arg(channelIndex), this};
	m_fader->hide();

	m_meterFader = new ChannelMeterFaderWidget(&mixerChannel->m_volumeModel, &mixerChannel->m_muteModel, this);
	m_meterFader->onStripClicked = [this]() {
		if (m_mixerView->isInputStripSelected() || m_mixerView->currentMixerChannel() != this)
		{
			m_mixerView->setCurrentMixerChannel(this);
		}
	};
	m_meterFader->onContextMenuRequested = [this](const QPoint& globalPos) {
		if (m_fader)
		{
			QContextMenuEvent ev(QContextMenuEvent::Mouse, QPoint(4, 4), globalPos);
			QCoreApplication::sendEvent(m_fader, &ev);
		}
	};

	// 4. Peak Readout Pill
	m_peakIndicator = new PeakIndicator(this);
	m_peakIndicator->setFixedHeight(16);
	connect(m_fader, &Fader::peakChanged, m_peakIndicator, &PeakIndicator::updatePeak);

	// 5. Side-by-side Pan & Stereo Separation knobs (saves ~34px vertical height!)
	m_panKnob = new Knob{KnobType::Small17, tr("PAN"), this, Knob::LabelRendering::LegacyFixedFontSize, tr("Channel panning")};
	m_panKnob->setModel(&mixerChannel->m_panModel);
	m_panKnob->setHintText(tr("Pan:"), "%");

	m_stereoWidthKnob = new Knob{KnobType::Small17, tr("SEP"), this, Knob::LabelRendering::LegacyFixedFontSize, tr("Stereo separation (-100% mono .. +100% wide)")};
	m_stereoWidthKnob->setModel(&mixerChannel->m_stereoWidthModel);
	m_stereoWidthKnob->setHintText(tr("Stereo sep:"), "%");

	auto* knobsRow = new QHBoxLayout();
	knobsRow->setContentsMargins(0, 0, 0, 0);
	knobsRow->setSpacing(4);
	knobsRow->addStretch(1);
	knobsRow->addWidget(m_panKnob);
	knobsRow->addWidget(m_stereoWidthKnob);
	knobsRow->addStretch(1);

	// 6. Sleek Studio Controls Grid: M | S / Ø | ⇄
	const QString muteStyle = QStringLiteral(
		"QPushButton { background: #1B2436; color: #94A3B8; border: 1px solid #2A364B; border-radius: 3px; font-size: 9px; font-weight: 700; padding: 0px; }"
		"QPushButton:hover { border-color: #EF4444; color: #FFFFFF; }"
		"QPushButton:checked { background: #7F1D1D; color: #FECACA; border-color: #EF4444; }");
	const QString soloStyle = QStringLiteral(
		"QPushButton { background: #1B2436; color: #94A3B8; border: 1px solid #2A364B; border-radius: 3px; font-size: 9px; font-weight: 700; padding: 0px; }"
		"QPushButton:hover { border-color: #10B981; color: #FFFFFF; }"
		"QPushButton:checked { background: #065F46; color: #6EE7B7; border-color: #10B981; }");
	const QString utilBtnStyle = QStringLiteral(
		"QPushButton { background: #1B2436; color: #94A3B8; border: 1px solid #2A364B; border-radius: 3px; font-size: 9px; font-weight: 700; padding: 0px; }"
		"QPushButton:hover { border-color: #38BDF8; color: #FFFFFF; }"
		"QPushButton:checked { background: #0284C7; color: #FFFFFF; border-color: #38BDF8; }");

	m_muteButton = new AutomatableButton(this, tr("Mute"));
	m_muteButton->setText(QStringLiteral("M"));
	m_muteButton->setToolTip(tr("Mute this channel"));
	m_muteButton->setCheckable(true);
	m_muteButton->setFixedHeight(18);
	m_muteButton->setStyleSheet(muteStyle);
	m_muteButton->setModel(&mixerChannel->m_muteModel);

	m_soloButton = new AutomatableButton(this, tr("Solo"));
	m_soloButton->setText(QStringLiteral("S"));
	m_soloButton->setToolTip(tr("Solo this channel"));
	m_soloButton->setCheckable(true);
	m_soloButton->setFixedHeight(18);
	m_soloButton->setStyleSheet(soloStyle);
	m_soloButton->setModel(&mixerChannel->m_soloModel);

	m_invertPhaseButton = new AutomatableButton(this, tr("Invert polarity (Ø)"));
	m_invertPhaseButton->setText(QStringLiteral("Ø"));
	m_invertPhaseButton->setCheckable(true);
	m_invertPhaseButton->setFixedHeight(18);
	m_invertPhaseButton->setToolTip(tr("Invert channel polarity (180° phase flip)"));
	m_invertPhaseButton->setStyleSheet(utilBtnStyle);
	m_invertPhaseButton->setModel(&mixerChannel->m_invertPhaseModel);

	m_swapStereoButton = new AutomatableButton(this, tr("Swap L/R"));
	m_swapStereoButton->setText(QStringLiteral("⇄"));
	m_swapStereoButton->setCheckable(true);
	m_swapStereoButton->setFixedHeight(18);
	m_swapStereoButton->setToolTip(tr("Swap Left and Right stereo channels"));
	m_swapStereoButton->setStyleSheet(utilBtnStyle);
	m_swapStereoButton->setModel(&mixerChannel->m_swapStereoModel);

	auto* btnGrid = new QGridLayout();
	btnGrid->setContentsMargins(0, 0, 0, 0);
	btnGrid->setHorizontalSpacing(2);
	btnGrid->setVerticalSpacing(2);
	btnGrid->addWidget(m_muteButton, 0, 0);
	btnGrid->addWidget(m_soloButton, 0, 1);
	btnGrid->addWidget(m_invertPhaseButton, 1, 0);
	btnGrid->addWidget(m_swapStereoButton, 1, 1);

	// 7. Compact PDC footer
	m_pdcLabel = new QLabel(QStringLiteral("0ms"), this);
	m_pdcLabel->setAlignment(Qt::AlignCenter);
	m_pdcLabel->setFixedHeight(14);
	m_pdcLabel->setFont(adjustedToPixelSize(font(), SMALL_FONT_SIZE));

	m_effectRackView = new EffectRackView{&mixerChannel->m_fxChain, mixerView->m_racksWidget};
	m_effectRackView->setFixedWidth(EffectRackView::DEFAULT_WIDTH);

	auto* mainLayout = new QVBoxLayout{this};
	mainLayout->setContentsMargins(5, 7, 5, 4);
	mainLayout->setSpacing(3);

	mainLayout->addLayout(headerRow);
	mainLayout->addLayout(sendRow);
	mainLayout->addWidget(m_meterFader, 1);
	mainLayout->addWidget(m_peakIndicator);
	mainLayout->addLayout(knobsRow);
	mainLayout->addLayout(btnGrid);
	mainLayout->addWidget(m_pdcLabel);

	updatePdcDisplay();
	connect(m_renameLineEdit, &QLineEdit::editingFinished, this, &MixerChannelView::renameFinished);

	setFocusPolicy(Qt::StrongFocus);
}

void MixerChannelView::updateChannelNumberBadge()
{
	if (!m_channelNumLabel) { return; }
	if (m_channelIndex == 0)
	{
		m_channelNumLabel->setText(QStringLiteral("M"));
		m_channelNumLabel->setStyleSheet(QStringLiteral(
			"background: #0C4A6E; color: #7DD3FC; border: 1px solid #0284C7; border-radius: 3px; font-family: monospace; font-size: 9px; font-weight: 800;"));
	}
	else
	{
		m_channelNumLabel->setText(QString::number(m_channelIndex));
		m_channelNumLabel->setStyleSheet(QStringLiteral(
			"background: #1B2436; color: #94A3B8; border: 1px solid #2A364B; border-radius: 3px; font-family: monospace; font-size: 9px; font-weight: 700;"));
	}
}

void MixerChannelView::updateMeterFader()
{
	if (!m_meterFader || !m_fader) { return; }
	m_meterFader->setLevels(m_fader->getPeak_L(), m_fader->getPeak_R());
	if (const auto* ch = mixerChannel(); ch && ch->color().has_value())
	{
		m_meterFader->setAccentColor(*ch->color());
	}
	else
	{
		m_meterFader->setAccentColor(isMasterChannel() ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#22D3EE")));
	}
}

void MixerChannelView::contextMenuEvent(QContextMenuEvent*)
{
	auto contextMenu = new CaptionMenu(mixerChannel()->m_name, this);

	if (!isMasterChannel()) // no move-options in master
	{
		contextMenu->addAction(tr("Move &left"), this, &MixerChannelView::moveChannelLeft);
		contextMenu->addAction(tr("Move &right"), this, &MixerChannelView::moveChannelRight);
	}

	contextMenu->addAction(tr("Rename &channel"), this, &MixerChannelView::renameChannel);
	contextMenu->addSeparator();

	if (!isMasterChannel()) // no remove-option in master
	{
		contextMenu->addAction(
			embed::getIconPixmap("cancel"), tr("R&emove channel"), this, &MixerChannelView::removeChannel);
		contextMenu->addSeparator();
	}

	contextMenu->addAction(
		embed::getIconPixmap("cancel"), tr("Remove &unused channels"), this, &MixerChannelView::removeUnusedChannels);
	contextMenu->addSeparator();

	auto colorMenu = QMenu{tr("Color"), this};
	colorMenu.setIcon(embed::getIconPixmap("colorize"));
	colorMenu.addAction(tr("Change"), this, &MixerChannelView::selectColor);
	colorMenu.addAction(tr("Reset"), this, &MixerChannelView::resetColor);
	colorMenu.addAction(tr("Pick random"), this, &MixerChannelView::randomizeColor);
	contextMenu->addMenu(&colorMenu);

	contextMenu->exec(QCursor::pos());
	delete contextMenu;
}

void MixerChannelView::paintEvent(QPaintEvent*)
{
	const auto channel = mixerChannel();
	const auto isActive = !m_mixerView->isInputStripSelected() && m_mixerView->currentMixerChannel() == this;
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
	const QColor bg = isActive ? QColor(QStringLiteral("#141F30")) : QColor(QStringLiteral("#101723"));
	const QColor border = isActive ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#233044"));

	p.setPen(QPen(border, isActive ? 1.5 : 1.0));
	p.setBrush(bg);
	p.drawRoundedRect(r, 5.0, 5.0);

	// Top 3px color accent bar
	QColor accent = isMasterChannel() ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#334155"));
	if (channel && channel->color().has_value())
	{
		accent = channel->m_muteModel.value() ? channel->color()->darker(200) : *channel->color();
	}
	else if (isActive)
	{
		accent = QColor(QStringLiteral("#22D3EE"));
	}
	p.setPen(Qt::NoPen);
	p.setBrush(accent);
	p.drawRoundedRect(QRectF(4.0, 1.5, width() - 8.0, 3.0), 1.5, 1.5);
}

void MixerChannelView::mousePressEvent(QMouseEvent*)
{
	if (m_mixerView->isInputStripSelected() || m_mixerView->currentMixerChannel() != this)
	{
		m_mixerView->setCurrentMixerChannel(this);
	}
}

void MixerChannelView::mouseDoubleClickEvent(QMouseEvent*)
{
	renameChannel();
}

void MixerChannelView::keyPressEvent(QKeyEvent* ke)
{
	if (ke->key() == Qt::Key_Enter || ke->key() == Qt::Key_Return)
	{
		if (m_inRename)
		{
			renameFinished();
		}
	}
	else
	{
		ke->ignore();
	}
}

void MixerChannelView::setChannelIndex(int index)
{
	m_channelIndex = index;
	updateChannelNumberBadge();
}

void MixerChannelView::renameChannel()
{
	m_inRename = true;
	setToolTip("");
	m_renameLineEdit->setReadOnly(false);
	m_renameLineEdit->setText(mixerChannel()->m_name);
	m_renameLineEdit->selectAll();
	m_renameLineEdit->setFocus();
}

void MixerChannelView::renameFinished()
{
	m_inRename = false;

	m_renameLineEdit->deselect();
	m_renameLineEdit->setReadOnly(true);

	auto newName = m_renameLineEdit->text();
	setFocus();

	const auto mc = mixerChannel();
	if (!newName.isEmpty() && mc->m_name != newName)
	{
		mc->m_name = newName;
		m_renameLineEdit->setText(elideName(newName));
		Engine::getSong()->setModified();
	}

	setToolTip(mc->m_name);
}

void MixerChannelView::resetColor()
{
	mixerChannel()->setColor(std::nullopt);
	Engine::getSong()->setModified();
	update();
}

void MixerChannelView::selectColor()
{
	const auto channel = mixerChannel();

	const auto initialColor = channel->color().value_or(backgroundActive().color());
	const auto* colorChooser = ColorChooser{this}.withPalette(ColorChooser::Palette::Mixer);
	const auto newColor = colorChooser->getColor(initialColor);

	if (!newColor.isValid()) { return; }

	channel->setColor(newColor);

	Engine::getSong()->setModified();
	update();
}

void MixerChannelView::randomizeColor()
{
	auto channel = mixerChannel();
	channel->setColor(ColorChooser::getPalette(ColorChooser::Palette::Mixer)[fastRand(48)]);
	Engine::getSong()->setModified();
	update();
}

bool MixerChannelView::confirmRemoval(int index)
{
	// if config variable is set to false, there is no need for user confirmation
	bool needConfirm = ConfigManager::inst()->value("ui", "mixerchanneldeletionwarning", "1").toInt();
	if (!needConfirm) { return true; }

	// is the channel is not in use, there is no need for user confirmation
	if (!getGUI()->mixerView()->getMixer()->isChannelInUse(index)) { return true; }

	QString messageRemoveTrack = tr("This Mixer Channel is being used.\n"
									"Are you sure you want to remove this channel?\n\n"
									"Warning: This operation can not be undone.");

	QString messageTitleRemoveTrack = tr("Confirm removal");
	QString askAgainText = tr("Don't ask again");
	auto askAgainCheckBox = new QCheckBox(askAgainText, nullptr);
	auto onCheckedStateChanged = [](auto state) {
		// Invert button state, if it's checked we *shouldn't* ask again
		ConfigManager::inst()->setValue("ui", "mixerchanneldeletionwarning", state != Qt::Unchecked ? "0" : "1");
	};

#if (QT_VERSION >= QT_VERSION_CHECK(6, 7, 0))
	connect(askAgainCheckBox, &QCheckBox::checkStateChanged, onCheckedStateChanged);
#else
	connect(askAgainCheckBox, &QCheckBox::stateChanged, onCheckedStateChanged);
#endif

	QMessageBox mb;
	mb.setText(messageRemoveTrack);
	mb.setWindowTitle(messageTitleRemoveTrack);
	mb.setIcon(QMessageBox::Warning);
	mb.addButton(QMessageBox::Cancel);
	mb.addButton(QMessageBox::Ok);
	mb.setCheckBox(askAgainCheckBox);
	mb.setDefaultButton(QMessageBox::Cancel);

	int answer = mb.exec();

	return answer == QMessageBox::Ok;
}

void MixerChannelView::removeChannel()
{
	if (!confirmRemoval(m_channelIndex)) { return; }
	auto mix = getGUI()->mixerView();
	mix->deleteChannel(m_channelIndex);
}

void MixerChannelView::removeUnusedChannels()
{
	auto mix = getGUI()->mixerView();
	mix->deleteUnusedChannels();
}

void MixerChannelView::moveChannelLeft()
{
	auto mix = getGUI()->mixerView();
	mix->moveChannelLeft(m_channelIndex);
}

void MixerChannelView::moveChannelRight()
{
	auto mix = getGUI()->mixerView();
	mix->moveChannelRight(m_channelIndex);
}

QString MixerChannelView::elideName(const QString& name)
{
	const int maxTextWidth = std::max(46, m_renameLineEdit->width() - 4);
	const auto metrics = QFontMetrics{m_renameLineEdit->font()};
	return metrics.elidedText(name, Qt::ElideRight, maxTextWidth);
}

MixerChannel* MixerChannelView::mixerChannel() const
{
	return Engine::mixer()->mixerChannel(m_channelIndex);
}

void MixerChannelView::reset()
{
	m_peakIndicator->resetPeakToMinusInf();
	m_lastDisplayedPdcSamples = -1;
	updatePdcDisplay();
}

void MixerChannelView::updatePdcDisplay()
{
	if (!m_pdcLabel) { return; }
	const MixerChannel* ch = mixerChannel();
	if (!ch) { return; }

	const int totalSamples = static_cast<int>(ch->outputLatencySamples());
	if (totalSamples == m_lastDisplayedPdcSamples) { return; }
	m_lastDisplayedPdcSamples = totalSamples;

	const double sr = Engine::audioEngine() ? static_cast<double>(Engine::audioEngine()->outputSampleRate()) : 44100.0;
	const double ms = sr > 0.0 ? (static_cast<double>(totalSamples) * 1000.0 / sr) : 0.0;

	if (totalSamples == 0)
	{
		m_pdcLabel->setText(QStringLiteral("0ms"));
		m_pdcLabel->setStyleSheet(QStringLiteral("color: #777777;"));
	}
	else
	{
		m_pdcLabel->setText(QStringLiteral("%1ms").arg(ms, 0, 'f', 1));
		m_pdcLabel->setStyleSheet(QStringLiteral("color: #ffb020; font-weight: bold;"));
	}

	const int arrival = static_cast<int>(ch->inputArrivalLatencySamples());
	const int ownFx = static_cast<int>(ch->m_fxChain.latencySamples());
	m_pdcLabel->setToolTip(
		tr("PDC output latency: %1 samples (%2 ms)\nInput arrival: %3 samples | Channel FX: %4 samples")
			.arg(totalSamples)
			.arg(ms, 0, 'f', 2)
			.arg(arrival)
			.arg(ownFx));
}

} // namespace lmms::gui
