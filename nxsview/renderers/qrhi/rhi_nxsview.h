/*
Nexus

Copyright(C) 2012 - Federico Ponchio
ISTI - Italian National Research Council - Visual Computing Lab

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License (http://www.gnu.org/licenses/gpl.txt).
*/
#ifndef NX_RHI_NXSVIEW_H
#define NX_RHI_NXSVIEW_H

#include <QColor>
#include <QWidget>
#include <QtWidgets/qrhiwidget.h>

#include "rhi_renderer.h"
#include "../../nxsview.h"

class QCloseEvent;
class QKeyEvent;
class QLabel;
class QMouseEvent;
class QPaintEvent;
class QWheelEvent;

class RhiNxsview : public QRhiWidget {
	Q_OBJECT

public:
	explicit RhiNxsview(Nxsview &view, QWidget *parent = nullptr);
	~RhiNxsview() override;

	nx::RhiRenderer renderer;

public slots:
	void getSnapshot();

protected:
	void initialize(QRhiCommandBuffer *cb) override;
	void render(QRhiCommandBuffer *cb) override;
	void releaseResources() override;
	void paintEvent(QPaintEvent *event) override;

private:
	Nxsview &view;
	bool rendererReady = false;
	QLabel *infoLabel = nullptr;
};

#endif // NX_RHI_NXSVIEW_H
