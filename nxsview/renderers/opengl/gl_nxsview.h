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
#ifndef NX_GLNXSVIEW_H
#define NX_GLNXSVIEW_H

#include "../../globalgl.h"

#include <iostream>
#include <QMatrix4x4>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QDebug>

#include "gl_renderer.h"
#include "gl_nexus_page_renderer.h"
#include "../../nexus_renderer.h"
#include "../../nexus_traversal.h"
#include "../../nxsview.h"

#include <memory>
#include <unordered_map>

class GLNxsview : public QOpenGLWidget {
	Q_OBJECT

public:
	bool share; //if true shares context with nexus at initialization
	nx::GLRenderer renderer;

	bool usesNexusRenderer() const { return useNexusRenderer; }

	GLNxsview(Nxsview &view, Nxsview::Backend backend, bool share,
	          QWidget *parent = nullptr);
	~GLNxsview();

	void getSnapshot();

protected:
	void initializeGL() override;
	void resizeGL(int w, int h) override;
	void paintGL() override;
	void cleanupGL();
	bool initializeNexusRenderer();
	void renderNexusFrame(const QMatrix4x4 &projection,
	                      const QVector3D &lightDirection,
	                      const int *viewport,
	                      const std::vector<QMatrix4x4> &modelViews);

	nx::Renderer &activeRenderer() {
		return renderer;
	}

private:
	Nxsview &view;
	QOpenGLShaderProgram backgroundProgram;
	QOpenGLShaderProgram lineProgram;
	unsigned int backgroundVertexArray = 0;
	unsigned int lineVertexArray = 0;
	unsigned int lineBuffer = 0;
	bool glReady = false;
	bool glCleaned = false;
	bool useNexusRenderer = false;
	nx::NexusRenderer nexusRenderer;
	nx::NexusTraversal nexusTraversal;
	nx::Stats nexusStats;
	nx::GLNexusPageRenderer nexusPageRenderer;
	std::unique_ptr<nx::NexusCache> nexusCache;
	std::unordered_map<const nx::Nexus3D *, nx::ModelCacheId> nexusModelIds;
	uint64_t nexusGeneration = 0;
};



#endif
