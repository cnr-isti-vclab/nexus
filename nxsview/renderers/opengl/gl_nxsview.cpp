#include "gl_nxsview.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QCloseEvent>
#include <QOpenGLContext>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSurfaceFormat>
#include <QVector4D>
#include <QWheelEvent>

#include "../../globalgl.h"

namespace {

constexpr auto backgroundVertexShader = R"(
#version 430 core
out float gradient;
const vec2 positions[3] = vec2[3](
    vec2(-1.0, -1.0),
    vec2( 3.0, -1.0),
    vec2(-1.0,  3.0)
);
void main() {
    vec2 position = positions[gl_VertexID];
    gl_Position = vec4(position, 1.0, 1.0);
    gradient = position.y * 0.5 + 0.5;
}
)";

constexpr auto backgroundFragmentShader = R"(
#version 430 core
in float gradient;
uniform vec3 topColor;
uniform vec3 bottomColor;
out vec4 fragColor;
void main() {
    fragColor = vec4(mix(bottomColor, topColor, gradient), 1.0);
}
)";

constexpr auto lineVertexShader = R"(
#version 430 core
layout(location = 0) in vec3 position;
uniform mat4 mvp;
void main() {
    gl_Position = mvp * vec4(position, 1.0);
}
)";

constexpr auto lineFragmentShader = R"(
#version 430 core
uniform vec3 color;
out vec4 fragColor;
void main() {
    fragColor = vec4(color, 1.0);
}
)";

QMatrix4x4 matrixFromColumnMajor(const float *matrix) {
	return QMatrix4x4(
		matrix[0], matrix[4], matrix[8], matrix[12],
		matrix[1], matrix[5], matrix[9], matrix[13],
		matrix[2], matrix[6], matrix[10], matrix[14],
		matrix[3], matrix[7], matrix[11], matrix[15]);
}

QVector3D colorVector(const nx::Rgba8 &color) {
	return QVector3D(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f);
}

bool initializeProgram(QOpenGLShaderProgram &program, const char *vertex,
                      const char *fragment) {
	if(!program.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
	   !program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) ||
	   !program.link()) {
		qWarning() << "Failed to initialize OpenGL view shader:" << program.log();
		program.removeAllShaders();
		return false;
	}
	return true;
}

} // namespace

GLNxsview::GLNxsview(QWidget *parent, bool _share):
	QOpenGLWidget(parent), Nxsview(), share(_share) {
	nexusStats.fps = 0.0f;
	QSurfaceFormat format;
	format.setRenderableType(QSurfaceFormat::OpenGL);
	format.setVersion(4, 3);
	format.setProfile(QSurfaceFormat::CoreProfile);
	format.setDepthBufferSize(24);
	format.setAlphaBufferSize(8);
	setFormat(format);

	setAutoFillBackground(false);
	setFocusPolicy(Qt::StrongFocus);
	setMouseTracking(true);

}

void GLNxsview::getSnapshot() {
	const QImage image = grabFramebuffer();
	const QString file = QFileDialog::getSaveFileName(
		this, tr("Select .png filename to save snapshot"), QString(), tr("Image (*.png)"));
	if(!file.isEmpty())
		image.save(file, "PNG");
}

GLNxsview::~GLNxsview() {
	cleanupGL();
}

void GLNxsview::initializeGL() {
	glCleaned = false;
	QObject::connect(context(), &QOpenGLContext::aboutToBeDestroyed,
	                 this, &GLNxsview::cleanupGL, Qt::DirectConnection);
	const QSurfaceFormat actualFormat = context()->format();
	if(actualFormat.depthBufferSize() < 24 || actualFormat.alphaBufferSize() < 8)
		qWarning() << "OpenGL context has insufficient depth/alpha buffers:"
		           << actualFormat;

	auto *gl = currentGLFunctions();
	while(gl->glGetError() != GL_NO_ERROR) {}

	const bool rendererInitialized = useNexusRenderer
		? initializeNexusRenderer()
		: (useGl4Renderer ? gl4Renderer.initialize() : renderer.initialize());
	if(!rendererInitialized ||
	   !initializeProgram(backgroundProgram, backgroundVertexShader,
	                      backgroundFragmentShader) ||
	   !initializeProgram(lineProgram, lineVertexShader, lineFragmentShader))
		return;

	gl->glGenVertexArrays(1, &backgroundVertexArray);
	gl->glGenVertexArrays(1, &lineVertexArray);
	gl->glGenBuffers(1, &lineBuffer);
	if(!backgroundVertexArray || !lineVertexArray || !lineBuffer) {
		qWarning() << "Failed to allocate OpenGL view resources";
		return;
	}

	std::array<GLfloat, 96> lineVertices{};
	std::size_t vertex = 0;
	constexpr int lineCount = 3;
	for(int i = 0; i <= lineCount; ++i) {
		for(int j = 0; j <= lineCount; ++j) {
			const GLfloat x = -1.0f + i * 2.0f / lineCount;
			const GLfloat y = -1.0f + j * 2.0f / lineCount;
			lineVertices[vertex++] = x;
			lineVertices[vertex++] = y;
			lineVertices[vertex++] = -2.0f;
			lineVertices[vertex++] = x;
			lineVertices[vertex++] = y;
			lineVertices[vertex++] = 2.0f;
		}
	}
	gl->glBindVertexArray(lineVertexArray);
	gl->glBindBuffer(GL_ARRAY_BUFFER, lineBuffer);
	gl->glBufferData(GL_ARRAY_BUFFER, sizeof(lineVertices), lineVertices.data(), GL_STATIC_DRAW);
	gl->glEnableVertexAttribArray(0);
	gl->glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(GLfloat), nullptr);
	gl->glBindVertexArray(0);

	gl->glEnable(GL_DEPTH_TEST);
	glReady = true;
}

void GLNxsview::cleanupGL() {
	if(!context() || glCleaned)
		return;
	glCleaned = true;
	QObject::disconnect(context(), &QOpenGLContext::aboutToBeDestroyed,
	                    this, &GLNxsview::cleanupGL);
	makeCurrent();
	auto *gl = currentGLFunctions();
	if(useNexusRenderer) {
		if(nexusCache)
			nexusCache->stop();
		nexusPageRenderer.releaseResources();
		for(const std::shared_ptr<nx::Nexus3D> &model : scene.nexusModels) {
			try {
				model->resetCacheState();
			} catch(const std::exception &error) {
				qWarning() << "Failed to reset Nexus model cache state:"
				           << error.what();
			}
		}
		nexusCache.reset();
		nexusModelIds.clear();
	} else if(useGl4Renderer)
		gl4Renderer.releaseResources();
	else
		renderer.releaseResources();
	backgroundProgram.removeAllShaders();
	lineProgram.removeAllShaders();
	if(lineBuffer)
		gl->glDeleteBuffers(1, &lineBuffer);
	if(lineVertexArray)
		gl->glDeleteVertexArrays(1, &lineVertexArray);
	if(backgroundVertexArray)
		gl->glDeleteVertexArrays(1, &backgroundVertexArray);
	lineBuffer = lineVertexArray = backgroundVertexArray = 0;
	glReady = false;
	doneCurrent();
}

bool GLNxsview::initializeNexusRenderer() {
	if(!nexusPageRenderer.initialize())
		return false;
	try {
		nexusCache = std::make_unique<nx::NexusCache>(
			renderSettings.ram_capacity_bytes, renderSettings.gpu_capacity_bytes);
		for(const std::shared_ptr<nx::Nexus3D> &model : scene.nexusModels) {
			const nx::ModelCacheId id = nexusCache->registerModel(model);
			nexusModelIds.emplace(model.get(), id);
		}
		nexusCache->start();
		return true;
	} catch(const std::exception &error) {
		qWarning() << "Failed to initialize Nexus cache:" << error.what();
		if(nexusCache)
			nexusCache->stop();
		nexusCache.reset();
		nexusModelIds.clear();
		nexusPageRenderer.releaseResources();
		return false;
	}
}

void GLNxsview::resizeGL(int w, int h) {
	currentGLFunctions()->glViewport(0, 0, w, h);
	if(h > 0)
		trackball.pixel_size = trackball_light.pixel_size = 2.0f / h;
}

void GLNxsview::renderNexusFrame(
	const QMatrix4x4 &projection, const QVector3D &lightDirection,
	const int *viewport, const std::vector<QMatrix4x4> &modelViews) {
	if(!nexusCache)
		throw std::logic_error("Nexus cache is not initialized");

	nexusCache->setRamCapacity(renderSettings.ram_capacity_bytes);
	nexusCache->setGpuCapacity(renderSettings.gpu_capacity_bytes);
	nexusPageRenderer.executeDeviceUpdates(*nexusCache);
	for(const std::string &error : nexusCache->takeErrors())
		qWarning() << "Nexus cache error:" << error.c_str();

	const auto now = std::chrono::steady_clock::now();
	if(nexusStats.time != std::chrono::steady_clock::time_point{}) {
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
			now - nexusStats.time).count();
		if(elapsed > 0) {
			const float fps = 1000.0f / static_cast<float>(elapsed);
			nexusStats.fps = 0.1f * fps + 0.9f * nexusStats.fps;
		}
	}
	nexusStats.resetAll();
	nexusStats.time = now;

	nx::CacheFrameRequest request;
	request.generation = ++nexusGeneration;
	std::map<nx::ModelCacheId, std::map<uint32_t, float>> priorities;
	for(std::size_t instance = 0; instance < scene.nodes.size(); ++instance) {
		const Scene::Node &sceneNode = scene.nodes[instance];
		if(!sceneNode.nexus3d)
			continue;
		auto id = nexusModelIds.find(sceneNode.nexus3d.get());
		if(id == nexusModelIds.end())
			throw std::logic_error("Nexus scene model has not been registered with the cache");

		nexusTraversal.metric.getView(projection.constData(),
		                              modelViews[instance].constData(), viewport);
		nx::InstanceDemand demand = nexusTraversal.select(
			*sceneNode.nexus3d, id->second, instance, renderSettings);
		if(!demand.render.nodes.empty())
			request.render.push_back(std::move(demand.render));
		for(const nx::NodePriority &priority : demand.load) {
			float &error = priorities[id->second][priority.node];
			error = std::max(error, priority.error);
		}
		nexusStats.instance_error = std::max(
			nexusStats.instance_error, nexusTraversal.instance_error);
	}

	for(auto &[model, modelPriorities] : priorities) {
		nx::ModelLoadRequest load;
		load.model = model;
		for(const auto &[node, error] : modelPriorities)
			load.nodes.push_back({node, error});
		request.load.push_back(std::move(load));
	}
	nexusStats.error = nexusStats.instance_error;

	std::shared_ptr<const nx::CacheSnapshot> snapshot = nexusCache->snapshot();
	nx::RenderCommandList commands =
		nexusRenderer.render(request, *snapshot, renderSettings);
	nexusCache->submit(std::move(request));
	nexusPageRenderer.render(commands, *snapshot, renderSettings, modelViews,
	                         projection, lightDirection, color, nexusStats);
}

void GLNxsview::paintGL() {
	auto *gl = currentGLFunctions();
	if(!glReady) {
		gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		return;
	}

	scene.update();
	advanceViewpointAnimation();

	GLint viewport[4]{};
	gl->glGetIntegerv(GL_VIEWPORT, viewport);
	if(viewport[2] <= 0 || viewport[3] <= 0)
		return;

	gl->glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	gl->glDisable(GL_SCISSOR_TEST);
	gl->glDisable(GL_BLEND);
	gl->glDisable(GL_STENCIL_TEST);
	gl->glDisable(GL_CULL_FACE);
	gl->glDisable(GL_RASTERIZER_DISCARD);
	gl->glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	gl->glDepthMask(GL_TRUE);
	gl->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	gl->glDisable(GL_DEPTH_TEST);
	gl->glDepthMask(GL_FALSE);
	gl->glBindVertexArray(backgroundVertexArray);
	backgroundProgram.bind();
	backgroundProgram.setUniformValue("topColor", colorVector(colorTop));
	backgroundProgram.setUniformValue("bottomColor", colorVector(colorBottom));
	gl->glDrawArrays(GL_TRIANGLES, 0, 3);
	backgroundProgram.release();
	gl->glDepthMask(GL_TRUE);
	gl->glEnable(GL_DEPTH_TEST);
	gl->glClear(GL_DEPTH_BUFFER_BIT);

	const QSize outputSize(viewport[2], viewport[3]);
	const float aspect = outputSize.width() / static_cast<float>(outputSize.height());
	const float fovRadians = renderSettings.fov * static_cast<float>(M_PI) / 360.0f;
	const float objectDistance = 1.0f / std::tan(fovRadians);
	QMatrix4x4 cameraView;
	cameraView.lookAt(QVector3D(0, 0, objectDistance), QVector3D(0, 0, 0),
	                  QVector3D(0, 1, 0));
	const QMatrix4x4 trackballMatrix = matrixFromColumnMajor(trackball.matrix().m);
	const QMatrix4x4 lightMatrix = matrixFromColumnMajor(trackball_light.matrix().m);
	const QVector3D lightDirection =
		(cameraView * lightMatrix * QVector4D(0, 0, 1, 0)).toVector3D();

	QMatrix4x4 projection;
	projection.perspective(renderSettings.fov, aspect, 0.1f, 1000.0f);

	nx::Renderer *active = useNexusRenderer ? nullptr : &activeRenderer();
	if(active) {
		if(useGl4Renderer) {
			gl4Renderer.setRamCapacity(renderSettings.ram_capacity_bytes);
			gl4Renderer.setGpuCapacity(renderSettings.gpu_capacity_bytes);
			gl4Renderer.setMeshColor(color);
		} else {
			renderer.setMeshColor(color);
		}
		active->startFrame();
	}
	auto setViewMatrices = [&](const QMatrix4x4 &viewProjection,
	                           const QMatrix4x4 &modelView,
	                           const QVector3D &light, const int *viewPort) {
		if(useGl4Renderer)
			gl4Renderer.setViewMatrices(viewProjection, modelView, light, viewPort);
		else
			renderer.setViewMatrices(viewProjection, modelView, light, viewPort);
	};
	std::vector<QMatrix4x4> modelViews;
	modelViews.reserve(scene.nodes.size());
	float znear = 1e20f;
	float zfar = 0;
	for(const Scene::Node &node : scene.nodes) {
		const QMatrix4x4 model = matrixFromColumnMajor(node.transform.m);
		const QMatrix4x4 modelView = cameraView * trackballMatrix * model;
		modelViews.push_back(modelView);
		if(active) {
			setViewMatrices(projection, modelView, lightDirection, viewport);
			if(renderSettings.extracting)
				active->getView();
			active->nearFar(node.nexus, znear, zfar);
		} else if(nx::NexusData *data = node.data(); data && data->loaded) {
			const nx::Sphere &sphere = data->boundingSphere();
			const QVector3D center = modelView.map(QVector3D(
				sphere.Center()[0], sphere.Center()[1], sphere.Center()[2]));
			const float radius = std::max({
				modelView.mapVector(QVector3D(sphere.Radius(), 0, 0)).length(),
				modelView.mapVector(QVector3D(0, sphere.Radius(), 0)).length(),
				modelView.mapVector(QVector3D(0, 0, sphere.Radius())).length()
			});
			const float depth = -center.z();
			if(depth + radius > 0) {
				znear = std::min(znear, std::max(0.001f, depth - radius));
				zfar = std::max(zfar, depth + radius);
			}
		}
	}
	if(zfar == 0)
		zfar = 10.0f;
	if(znear == 1e20f)
		znear = 0.1f;
	if(znear < 0.0001f)
		znear = zfar / 1000.0f;

	projection.setToIdentity();
	projection.perspective(renderSettings.fov, aspect, znear, zfar);

	if(!default_trackball) {
		gl->glBindVertexArray(lineVertexArray);
		lineProgram.bind();
		lineProgram.setUniformValue("mvp", projection * cameraView * lightMatrix);
		lineProgram.setUniformValue("color", QVector3D(0.8f, 0.8f, 0.0f));
		gl->glDrawArrays(GL_LINES, 0, 32);
		lineProgram.release();
	}

	if(useNexusRenderer) {
		try {
			renderNexusFrame(projection, lightDirection, viewport, modelViews);
		} catch(const std::exception &error) {
			qWarning() << "Nexus render failed:" << error.what();
		} catch(const char *error) {
			qWarning() << "Nexus render failed:"
			           << (error ? error : "unknown error");
		}
	} else {
		for(std::size_t instance = 0; instance < scene.nodes.size(); ++instance) {
			setViewMatrices(projection, modelViews[instance], lightDirection, viewport);
			active->render(scene.nodes[instance].nexus, renderSettings,
			               renderSettings.extracting);
		}
		if(renderSettings.extracting)
			active->endFrame();
	}

	if(hasToPick) {
		hasToPick = false;
		const qreal dpr = devicePixelRatioF();
		const int pixelX = std::clamp(static_cast<int>(pickX * dpr), 0, viewport[2] - 1);
		const int pixelY = std::clamp(static_cast<int>(pickY * dpr), 0, viewport[3] - 1);
		GLfloat depth = 1.0f;
		gl->glReadPixels(pixelX, pixelY, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
		bool invertible = false;
		const QMatrix4x4 inverseViewProjection =
			(projection * cameraView * trackballMatrix).inverted(&invertible);
		if(depth < 1.0f && invertible) {
			const QVector4D clip(
				2.0f * (pixelX + 0.5f) / viewport[2] - 1.0f,
				2.0f * (pixelY + 0.5f) / viewport[3] - 1.0f,
				depth * 2.0f - 1.0f, 1.0f);
			QVector4D world = inverseViewProjection * clip;
			if(!qFuzzyIsNull(world.w())) {
				world /= world.w();
				trackball.translate({world.x(), world.y(), world.z()});
				trackball.scale(1.25f);
				QCursor::setPos(mapToGlobal(QPoint(width() / 2 + 2, height() / 2 + 2)));
			}
		}
	}

	gl->glBindVertexArray(0);
	if(renderSettings.info) {
		QPainter painter(this);
		const nx::Stats &stats = useNexusRenderer ? nexusStats : activeRenderer().stats;
		QStringList text;
		text << QString("Fps: %1").arg(stats.fps, 0, 'f', 2);
		text << QString("Err: %1").arg(stats.instance_error, 0, 'f', 2);
		text << QString("Drawing: %1 M tri").arg(stats.rendered / static_cast<float>(1 << 20), 0, 'f', 2);
		if(useGl4Renderer) {
			text << QString("GPU resident: %1 / %2 Mb")
			            .arg(gl4Renderer.gpuUsage() / (1 << 20))
			            .arg(gl4Renderer.getGpuCapacity() / (1 << 20));
			text << QString("RAM resident: %1 / %2 Mb")
			            .arg(gl4Renderer.ramUsage() / (1 << 20))
			            .arg(gl4Renderer.getRamCapacity() / (1 << 20));
		} else if(useNexusRenderer && nexusCache) {
			text << QString("GPU resident: %1 / %2 Mb")
			            .arg(nexusCache->gpuUsed() / (1 << 20))
			            .arg(nexusCache->gpuCapacity() / (1 << 20));
			text << QString("RAM resident: %1 / %2 Mb")
			            .arg(nexusCache->ramUsed() / (1 << 20))
			            .arg(nexusCache->ramCapacity() / (1 << 20));
		} else {
			text << QString("Gpu cache: %1 / %2 Mb")
			            .arg(scene.controller.caches[1]->size() / (1 << 20))
			            .arg(scene.controller.caches[1]->capacity() / (1 << 20));
			text << QString("Ram cache: %1 / %2 Mb")
			            .arg(scene.controller.caches[0]->size() / (1 << 20))
			            .arg(scene.controller.caches[0]->capacity() / (1 << 20));
		}
		text << QString("Patch rendered: %1").arg(stats.patch_rendered);
		text << QString("Node rendered: %1").arg(stats.node_rendered);
		text << QString("Frustum culled: %1").arg(stats.frustum_culled);
		painter.setPen(Qt::white);
		painter.setRenderHint(QPainter::TextAntialiasing);
		for(int i = 0; i < text.size(); ++i)
			painter.drawText(10, height() - (120 - 15 * i), text[i]);
	}
	if(playing)
		update();
}

void GLNxsview::wheelEvent(QWheelEvent *event) {
	handleWheelEvent(event, height());
}

void GLNxsview::mouseMoveEvent(QMouseEvent *event) {
	handleMouseMoveEvent(event, height());
}

void GLNxsview::mousePressEvent(QMouseEvent *event) {
	handleMousePressEvent(event, height());
}

void GLNxsview::mouseReleaseEvent(QMouseEvent *event) {
	handleMouseReleaseEvent(event, height());
}

void GLNxsview::mouseDoubleClickEvent(QMouseEvent *event) {
	handleMouseDoubleClickEvent(event, height());
}

void GLNxsview::keyReleaseEvent(QKeyEvent *event) {
	handleKeyReleaseEvent(event);
}

void GLNxsview::keyPressEvent(QKeyEvent *event) {
	handleKeyPressEvent(event);
}

void GLNxsview::closeEvent(QCloseEvent *) {
	handleCloseEvent(nullptr);
}
