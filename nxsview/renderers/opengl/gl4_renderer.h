#ifndef NX_GL4_RENDERER_H
#define NX_GL4_RENDERER_H

#include "gl_renderer.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace nx {

class GL4Renderer : public GLRenderer {
public:
	void releaseResources();
	void setRamCapacity(uint64_t bytes) override { ramCapacity = bytes; }
	void setGpuCapacity(uint64_t bytes) override { gpuCapacity = bytes; }
	void endFrame() {}

	uint64_t ramUsage() const { return usedRamBytes; }
	uint64_t gpuUsage() const { return usedGpuBytes; }
	uint64_t getRamCapacity() const { return ramCapacity; }
	uint64_t getGpuCapacity() const { return gpuCapacity; }

protected:
	Action expand(HeapNode node) override;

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
};

} // namespace nx

#endif // NX_GL4_RENDERER_H
