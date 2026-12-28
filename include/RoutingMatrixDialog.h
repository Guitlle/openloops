/*
 * RoutingMatrixDialog.h - Visual Audio Bus & I/O Routing Matrix for OpenLoops Studio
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

#ifndef OPENLOOPS_ROUTING_MATRIX_DIALOG_H
#define OPENLOOPS_ROUTING_MATRIX_DIALOG_H

#include <QDialog>

class QLabel;
class QTableWidget;

namespace lmms
{
class Mixer;

namespace gui
{

class MixerView;

class RoutingMatrixDialog : public QDialog
{
	Q_OBJECT
public:
	explicit RoutingMatrixDialog(Mixer* mixer, MixerView* mixerView = nullptr, QWidget* parent = nullptr);
	~RoutingMatrixDialog() override = default;

public slots:
	void rebuildMatrix();

private slots:
	void onCellClicked(int row, int col);
	void onCellContextMenu(const QPoint& pos);
	void onAddBusClicked();
	void applyPreset(const QString& presetId);

private:
	void updateHeaderStatus();
	void styleMatrixCell(int row, int col);

	Mixer* m_mixer = nullptr;
	MixerView* m_mixerView = nullptr;
	QLabel* m_statusLabel = nullptr;
	QTableWidget* m_table = nullptr;
	int m_numOutputPairCols = 4;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_ROUTING_MATRIX_DIALOG_H
