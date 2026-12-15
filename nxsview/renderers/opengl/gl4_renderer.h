#ifndef NX_GL4_RENDERER_H
#define NX_GL4_RENDERER_H

#include "../../renderer.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <QMatrix4x4>
#include <QOpenGLShaderProgram>
#include <QVector3D>

namespace nx {

class GL4Renderer : public Renderer {
public:
	using Renderer::getView;

	bool initialize();
	void releaseResources();
	void setViewMatrices(const QMatrix4x4 &projection,
	                     const QMatrix4x4 &modelView,
	                     const QVector3D &lightDirection,
	                     const int *viewport);
	void setMeshColor(Rgba8 color) { color.a = 255; meshColor = color; }
	void getView() override;
	void setRamCapacity(uint64_t bytes) { ramCapacity = bytes; }
	void setGpuCapacity(uint64_t bytes) { gpuCapacity = bytes; }
	void endFrame() override {}

	uint64_t ramUsage() const { return usedRamBytes; }
	uint64_t gpuUsage() const { return usedGpuBytes; }
	uint64_t getRamCapacity() const { return ramCapacity; }
	uint64_t getGpuCapacity() const { return gpuCapacity; }

protected:
	Action expand(HeapNode node) override;
	void beginRender(const RenderOptions &options) override;
	void renderSelected(GLNexus *nexus, const RenderOptions &options,
	                    const RenderSettings &settings) override;
	void endRender(const RenderOptions &options) override;

private:
	struct MacronodeResidency {
		bool ram = false;
		bool gpu = false;
		uint64_t lastUsedFrame = 0;
		float screenError = 0;
		uint64_t screenErrorFrame = 0;
		bool hasScreenError = false;
	};

	using ModelResidency = std::vector<MacronodeResidency>;

	MacronodeResidency &residencyFor(GLNexus *nexus, uint32_t node);
	bool ensureResident(GLNexus *nexus, uint32_t node);
	bool evictOneGpu(GLNexus *exceptNexus, uint32_t exceptNode);
	bool evictOneRam(GLNexus *exceptNexus, uint32_t exceptNode);
	void dropGpu(GLNexus *nexus, uint32_t node, MacronodeResidency &residency);
	void dropRam(GLNexus *nexus, uint32_t node, MacronodeResidency &residency);

	std::unordered_map<GLNexus *, ModelResidency> residency;
	uint64_t ramCapacity = 512ull * 1000 * 1000;
	uint64_t gpuCapacity = 256ull * 1000 * 1000;
	uint64_t usedRamBytes = 0;
	uint64_t usedGpuBytes = 0;
	QOpenGLShaderProgram program;
	QMatrix4x4 projectionMatrix;
	QMatrix4x4 modelViewMatrix;
	QVector3D lightDirection{0.0f, 0.0f, 1.0f};
	int currentViewport[4]{};
	Rgba8 meshColor{255, 255, 255, 255};
	unsigned int vertexArray = 0;
	bool initialized = false;
};

} // namespace nx

#endif // NX_GL4_RENDERER_H
