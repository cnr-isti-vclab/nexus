/*
Nexus

Copyright(C) 2012 - Federico Ponchio
ISTI - Italian National Research Council - Visual Computing Lab

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License (http://www.gnu.org/licenses/gpl.txt)
for more details.
*/
#include <iostream>
#include <algorithm>
#include <cmath>

#include <QColorDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "nxsview.h"
#include "renderers/opengl/gl_nxsview.h"
#include "renderers/qrhi/rhi_nxsview.h"

using namespace std;
using namespace nx;

Nxsview::Nxsview(Backend backend, bool share, QWidget *parent):
	QWidget(parent),
    default_trackball(true), button(Trackball::BUTTON_NONE),
    current_viewpoint(static_cast<quint32>(-1)), current_time(-1), playing(false),
    hasToPick(false), pickX(0), pickY(0) {
	setWindowTitle(tr("NxsView - ISTI-CNR"));
    colorBottom = Rgba8{64, 64, 128, 1};
    colorTop = Rgba8{0, 0, 0, 1};
    color = Rgba8{200, 200, 200, 1};
	createInterface(backend, share);
}

Nxsview::~Nxsview() {
	delete renderWidget;
}

void Nxsview::createInterface(Backend backend, bool share) {
	auto *layout = new QHBoxLayout(this);
	if(backend == Backend::QRhi) {
		rhiWidget = new RhiNxsview(*this, this);
		renderWidget = rhiWidget;
	} else {
		glWidget = new GLNxsview(*this, backend, share, this);
		renderWidget = glWidget;
	}
	renderWidget->setMinimumSize(800, 600);
	renderWidget->setFocusPolicy(Qt::StrongFocus);
	renderWidget->installEventFilter(this);
	layout->addWidget(renderWidget, 1);

	auto *controls = new QVBoxLayout;
	layout->addLayout(controls);

	auto *viewGroup = new QGroupBox(tr("View:"), this);
	auto *viewLayout = new QVBoxLayout(viewGroup);
	trianglesControl = new QCheckBox(tr("Triangles"), viewGroup);
	normalsControl = new QCheckBox(tr("Normals"), viewGroup);
	colorsControl = new QCheckBox(tr("Colors"), viewGroup);
	patchesControl = new QCheckBox(tr("Patches"), viewGroup);
	for(QCheckBox *check : {trianglesControl, normalsControl, colorsControl,
	                         patchesControl})
		viewLayout->addWidget(check);
	trianglesControl->setChecked(true);
	normalsControl->setChecked(true);
	colorsControl->setChecked(true);

	auto *light = new QPushButton(tr("Light"), viewGroup);
	light->setCheckable(true);
	auto *snapshot = new QPushButton(tr("Snapshot"), viewGroup);
	viewLayout->addWidget(light);
	viewLayout->addWidget(snapshot);

	fovControl = new QSpinBox(viewGroup);
	fovControl->setRange(5, 120);
	fovControl->setSingleStep(10);
	fovControl->setValue(30);
	renderSettings.fov = 30.0f;
	auto *viewForm = new QFormLayout;
	viewForm->addRow(tr("Fov"), fovControl);
	viewLayout->addLayout(viewForm);
	infoControl = new QCheckBox(tr("Info"), viewGroup);
	viewLayout->addWidget(infoControl);
	controls->addWidget(viewGroup);

	auto *colorsGroup = new QGroupBox(tr("Colors:"), this);
	auto *colorsLayout = new QVBoxLayout(colorsGroup);
	auto *top = new QPushButton(tr("top"), colorsGroup);
	auto *bottom = new QPushButton(tr("bottom"), colorsGroup);
	auto *meshColor = new QPushButton(tr("mesh"), colorsGroup);
	colorsLayout->addWidget(top);
	colorsLayout->addWidget(bottom);
	colorsLayout->addWidget(meshColor);
	controls->addWidget(colorsGroup);

	auto *parametersGroup = new QGroupBox(tr("Parameters:"), this);
	auto *parametersLayout = new QFormLayout(parametersGroup);
	extractionControl = new QCheckBox(tr("Extract"), parametersGroup);
	extractionControl->setChecked(true);
	primitivesControl = new QDoubleSpinBox(parametersGroup);
	primitivesControl->setDecimals(1);
	primitivesControl->setMaximum(100);
	errorControl = new QDoubleSpinBox(parametersGroup);
	errorControl->setDecimals(1);
	errorControl->setMaximum(100);
	gpuControl = new QDoubleSpinBox(parametersGroup);
	gpuControl->setDecimals(0);
	gpuControl->setMaximum(24000);
	gpuControl->setSingleStep(10);
	ramControl = new QDoubleSpinBox(parametersGroup);
	ramControl->setDecimals(0);
	ramControl->setMaximum(48000);
	ramControl->setSingleStep(100);
	parametersLayout->addRow(extractionControl);
	parametersLayout->addRow(tr("MTri"), primitivesControl);
	parametersLayout->addRow(tr("Error"), errorControl);
	parametersLayout->addRow(tr("Gpu"), gpuControl);
	parametersLayout->addRow(tr("Ram"), ramControl);
	controls->addWidget(parametersGroup);
	controls->addStretch();

	connect(light, &QPushButton::toggled, this,
	        [this](bool on) { lightTrackball(on); });
	if(glWidget)
		connect(snapshot, &QPushButton::clicked, glWidget, &GLNxsview::getSnapshot);
	else
		connect(snapshot, &QPushButton::clicked, rhiWidget, &RhiNxsview::getSnapshot);
	connect(trianglesControl, &QCheckBox::toggled, this,
	        [this](bool on) { setTriangles(on); });
	connect(normalsControl, &QCheckBox::toggled, this,
	        [this](bool on) { setNormals(on); });
	connect(colorsControl, &QCheckBox::toggled, this,
	        [this](bool on) { setColors(on); });
	connect(patchesControl, &QCheckBox::toggled, this,
	        [this](bool on) { setPatches(on); });
	connect(fovControl, &QSpinBox::valueChanged, this,
	        [this](int value) { setFov(value); });
	connect(infoControl, &QCheckBox::toggled, this,
	        [this](bool on) { setInfo(on); });
	connect(extractionControl, &QCheckBox::toggled, this,
	        [this](bool on) { setExtraction(on); });
	connect(primitivesControl, &QDoubleSpinBox::valueChanged, this,
	        [this](double value) { setPrimitives(value); });
	connect(errorControl, &QDoubleSpinBox::valueChanged, this,
	        [this](double value) { setError(value); });
	connect(gpuControl, &QDoubleSpinBox::valueChanged, this,
	        [this](double value) { setGpu(value); });
	connect(ramControl, &QDoubleSpinBox::valueChanged, this,
	        [this](double value) { setRam(value); });
	connect(top, &QPushButton::clicked, this, [this] { setColorTop(this); });
	connect(bottom, &QPushButton::clicked, this, [this] { setColorBottom(this); });
	connect(meshColor, &QPushButton::clicked, this, [this] {
		setColor(this);
		if(rhiWidget) {
			rhiWidget->renderer.setMeshColor(color);
		}
	});
}

void Nxsview::requestUpdate() {
	if(renderWidget)
		renderWidget->update();
}

bool Nxsview::eventFilter(QObject *watched, QEvent *event) {
	if(watched != renderWidget)
		return QWidget::eventFilter(watched, event);

	switch(event->type()) {
	case QEvent::Wheel:
		handleWheelEvent(static_cast<QWheelEvent *>(event), renderWidget->height());
		return true;
	case QEvent::MouseMove:
		handleMouseMoveEvent(static_cast<QMouseEvent *>(event), renderWidget->height());
		return true;
	case QEvent::MouseButtonPress:
		handleMousePressEvent(static_cast<QMouseEvent *>(event), renderWidget->height());
		renderWidget->grabMouse();
		return true;
	case QEvent::MouseButtonRelease:
		handleMouseReleaseEvent(static_cast<QMouseEvent *>(event), renderWidget->height());
		if(QWidget::mouseGrabber() == renderWidget)
			renderWidget->releaseMouse();
		return true;
	case QEvent::MouseButtonDblClick:
		handleMouseDoubleClickEvent(static_cast<QMouseEvent *>(event), renderWidget->height());
		return true;
	case QEvent::KeyRelease:
		handleKeyReleaseEvent(static_cast<QKeyEvent *>(event));
		return true;
	case QEvent::KeyPress:
		handleKeyPressEvent(static_cast<QKeyEvent *>(event));
		return true;
	default:
		return QWidget::eventFilter(watched, event);
	}
}

void Nxsview::setTriangles(bool on) {
	QSignalBlocker blocker(trianglesControl);
	trianglesControl->setChecked(on);
	renderSettings.setMode(RenderSettings::TRIANGLES, on);
	requestUpdate();
}
void Nxsview::setNormals(bool on) {
	QSignalBlocker blocker(normalsControl);
	normalsControl->setChecked(on);
	renderSettings.setMode(RenderSettings::NORMALS, on);
	requestUpdate();
}
void Nxsview::setColors(bool on) {
	QSignalBlocker blocker(colorsControl);
	colorsControl->setChecked(on);
	renderSettings.setMode(RenderSettings::COLORS, on);
	requestUpdate();
}
void Nxsview::setPatches(bool on) {
	QSignalBlocker blocker(patchesControl);
	patchesControl->setChecked(on);
	renderSettings.setMode(RenderSettings::PATCHES, on);
	requestUpdate();
}
void Nxsview::setExtraction(bool on) {
	QSignalBlocker blocker(extractionControl);
	extractionControl->setChecked(on);
	renderSettings.extracting = on;
	requestUpdate();
}
void Nxsview::setFov(int value) {
	QSignalBlocker blocker(fovControl);
	fovControl->setValue(value);
	renderSettings.fov = value;
	requestUpdate();
}
void Nxsview::setInfo(bool on) {
	QSignalBlocker blocker(infoControl);
	infoControl->setChecked(on);
	renderSettings.info = on;
	requestUpdate();
}
void Nxsview::setPrimitives(double value) {
	QSignalBlocker blocker(primitivesControl);
	primitivesControl->setValue(value);
	renderSettings.setMaxPrimitives(static_cast<uint32_t>(value * (1 << 20)));
}
void Nxsview::setError(double value) {
	QSignalBlocker blocker(errorControl);
	errorControl->setValue(value);
	renderSettings.setError(value);
	requestUpdate();
}
void Nxsview::setGpu(double value)        {
	QSignalBlocker blocker(gpuControl);
	gpuControl->setValue(value);
    const uint64_t capacity = static_cast<uint64_t>(value * (1 << 20));
    if(scene.nexusModels.empty())
        scene.controller.setGpu(capacity);
    renderSettings.setGpuCapacity(capacity);
    requestUpdate();
}
void Nxsview::setRam(double value) {
	QSignalBlocker blocker(ramControl);
	ramControl->setValue(value);
    const uint64_t capacity = static_cast<uint64_t>(value * (1 << 20));
    if(scene.nexusModels.empty())
        scene.controller.setRam(capacity);
    renderSettings.setRamCapacity(capacity);
    requestUpdate();
}

void Nxsview::setColor(QWidget *parent) {
    QColor selected = QColorDialog::getColor(QColor(color.r, color.g, color.b), parent);
    if(!selected.isValid()) return;
    color = Rgba8{static_cast<uint8_t>(selected.red()), static_cast<uint8_t>(selected.green()), static_cast<uint8_t>(selected.blue()), 0};
    requestUpdate();
}

void Nxsview::setColorTop(QWidget *parent) {
    QColor selected = QColorDialog::getColor(QColor(colorTop.r, colorTop.g, colorTop.b), parent);
    if(!selected.isValid()) return;
    colorTop = Rgba8{static_cast<uint8_t>(selected.red()), static_cast<uint8_t>(selected.green()), static_cast<uint8_t>(selected.blue()), 0};
    requestUpdate();
}

void Nxsview::setColorBottom(QWidget *parent) {
    QColor selected = QColorDialog::getColor(QColor(colorBottom.r, colorBottom.g, colorBottom.b), parent);
    if(!selected.isValid()) return;
    colorBottom = Rgba8{static_cast<uint8_t>(selected.red()), static_cast<uint8_t>(selected.green()), static_cast<uint8_t>(selected.blue()), 0};
    requestUpdate();
}

void Nxsview::zoomIn() { trackball.wheel(1); requestUpdate(); }
void Nxsview::zoomOut() { trackball.wheel(-1); requestUpdate(); }

void Nxsview::advanceViewpointAnimation() {
    if(!playing || current_time < 0) return;

    current_time += time.restart() / 1000.0f;
    int viewpoint = static_cast<int>(floor(current_time));
    if(viewpoint >= static_cast<int>(viewpoints.size()) - 1) {
        playing = false;
        return;
    }

    Trackball::Pose pose;
    pose.scale = 0;
    float totalWeight = 0;
    for(int i = viewpoint - 6; i < viewpoint + 6; ++i) {
        if(i < 0 || i >= static_cast<int>(viewpoints.size())) continue;
        float delta = current_time - i;
        float weight = exp(-delta * delta);
        totalWeight += weight;
        pose += viewpoints[i] * weight;
    }
    if(totalWeight > 0)
        trackball.pose = pose * (1 / totalWeight);
}

static int qtButtons(Qt::MouseButton qtButton, Qt::KeyboardModifiers modifiers) {
    int result = Trackball::BUTTON_NONE;
    if(qtButton & Qt::LeftButton) result |= Trackball::BUTTON_LEFT;
    if(qtButton & Qt::RightButton) result |= Trackball::BUTTON_RIGHT;
    if(qtButton & Qt::MiddleButton) result |= Trackball::BUTTON_MIDDLE;
    if(modifiers & Qt::ControlModifier) result |= Trackball::KEY_CTRL;
    return result;
}

void Nxsview::handleWheelEvent(QWheelEvent *event, int) {
    if(event->angleDelta().y() > 0) trackball.wheel(1);
    else trackball.wheel(-1);
    requestUpdate();
}

void Nxsview::handleMouseMoveEvent(QMouseEvent *event, int height) {
    auto pos = event->position();
    if(default_trackball) trackball.mouseMove(pos.x(), height - pos.y());
    else trackball_light.mouseMove(pos.x(), height - pos.y());
    requestUpdate();
}

void Nxsview::handleMousePressEvent(QMouseEvent *event, int height) {
    auto pos = event->position();
    button = qtButtons(event->button(), event->modifiers());
    if(default_trackball) trackball.mouseDown(pos.x(), height - pos.y(), button);
    else trackball_light.mouseDown(pos.x(), height - pos.y(), button);
    requestUpdate();
}

void Nxsview::handleMouseReleaseEvent(QMouseEvent *event, int height) {
    auto pos = event->position();
    if(default_trackball) trackball.mouseUp(pos.x(), height - pos.y(), button);
    else trackball_light.mouseUp(pos.x(), height - pos.y(), button);
}

void Nxsview::handleMouseDoubleClickEvent(QMouseEvent *event, int height) {
    auto pos = event->position();
    hasToPick = true;
    pickX = pos.x();
    pickY = height - pos.y();
    requestUpdate();
}

void Nxsview::handleKeyReleaseEvent(QKeyEvent *event) {
    event->ignore();
    if(event->modifiers() == Qt::ControlModifier || event->modifiers() == Qt::ShiftModifier || event->modifiers() == Qt::AltModifier)
        return;
    if(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) return;

    switch(event->key()) {
    case Qt::Key_H:
        cout << "Keyboard shortcuts:\n"
             << "h : print this help sheet\n"
             << "r : reset trackball\n"
             << "p : print trackball\n"
             << "s : save trackball\n"
             << "l : load trackball\n\n"
             << "[ctrl+s] : save camera path\n"
             << "[ctrl+l] : load camera path\n\n"
             << "[enter] : insert viewpoint (after current viewpoint)\n"
             << "[canc] : delete current viewpoint\n"
             << "[home] : go to first viewpoint\n"
             << "[PgDn] : go to next viewpoint\n"
             << "[PgUp] : go to previous viewpoint\n"
             << "[end] : go to last viewpoint\n\n"
             << "[space] : play\n"
             << "[space] : pause\n"
             << "[ctrl+r] : record (starts from beginning)\n";
        break;
    case Qt::Key_S:
        saved_pose = trackball.pose;
        break;
    case Qt::Key_L:
        trackball.pose = saved_pose;
        break;
    case Qt::Key_R:
        trackball.reset();
        break;
    case Qt::Key_P:
        if(!scene.nodes.empty()) {
            Matrix4f matrix = trackball.matrix() * scene.nodes[0].transform;
            for(int i = 0; i < 16; ++i) {
                cout << matrix.m[i];
                if(i != 15) cout << ", ";
            }
            cout << endl;
        }
        break;
    case Qt::Key_Return: {
        size_t insertAt = current_viewpoint == static_cast<quint32>(-1) ? 0 : current_viewpoint + 1;
        insertAt = std::min(insertAt, viewpoints.size());
        viewpoints.insert(viewpoints.begin() + insertAt, trackball.pose);
        current_viewpoint = static_cast<quint32>(insertAt);
        cout << "Viewpoint created: " << current_viewpoint << endl;
        break;
    }
    case Qt::Key_Home:
        if(!viewpoints.empty()) {
            current_time = current_viewpoint = 0;
            trackball.pose = viewpoints.front();
            cout << "Viewpoint: " << current_viewpoint << endl;
        }
        break;
    case Qt::Key_End:
        if(!viewpoints.empty()) {
            current_viewpoint = static_cast<quint32>(viewpoints.size() - 1);
            current_time = current_viewpoint;
            trackball.pose = viewpoints.back();
            cout << "Viewpoint: " << current_viewpoint << endl;
        }
        break;
    case Qt::Key_PageDown:
        if(!viewpoints.empty() && current_viewpoint < viewpoints.size() - 1) {
            ++current_viewpoint;
            current_time = current_viewpoint;
            trackball.pose = viewpoints[current_viewpoint];
            cout << "Viewpoint: " << current_viewpoint << endl;
        }
        break;
    case Qt::Key_PageUp:
        if(current_viewpoint > 0 && current_viewpoint < viewpoints.size()) {
            --current_viewpoint;
            current_time = current_viewpoint;
            trackball.pose = viewpoints[current_viewpoint];
            cout << "Viewpoint: " << current_viewpoint << endl;
        }
        break;
    case Qt::Key_Delete:
        if(!viewpoints.empty() && current_viewpoint < viewpoints.size()) {
            viewpoints.erase(viewpoints.begin() + current_viewpoint);
            if(viewpoints.empty()) {
                current_viewpoint = static_cast<quint32>(-1);
                current_time = -1;
            } else {
                if(current_viewpoint >= viewpoints.size()) current_viewpoint = static_cast<quint32>(viewpoints.size() - 1);
                current_time = current_viewpoint;
                trackball.pose = viewpoints[current_viewpoint];
            }
        }
        cout << "Viewpoint: " << current_viewpoint << endl;
        break;
    case Qt::Key_Space:
        playing = !playing;
        if(playing) time.start();
        break;
    default:
        break;
    }
    requestUpdate();
}

void Nxsview::handleKeyPressEvent(QKeyEvent *event) {
    event->ignore();
}
