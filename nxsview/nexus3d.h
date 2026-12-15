#ifndef NX_NEXUS3D_H
#define NX_NEXUS3D_H

#include "../src/core/nexusdata.h"

#include <cstdint>
#include <vector>

namespace nx {

enum class NodeStatus : uint8_t {
	Unloaded,
	LoadingRAM,
	ResidentRAM,
	LoadingGPU,
	ResidentGPU
};

class Nexus3D : public NexusData {
public:
	Nexus3D();
	~Nexus3D() override;

	void initIndex() override;
	void flush() override;
	bool isReady() const { return loaded; }
	void resetErrors();
	void resetCacheState();
	void setError(uint32_t node, float priority);
	float nodeError(uint32_t node) const;

private:
	friend class NexusCache;

	std::vector<NodeStatus> status;
	std::vector<float> error;
};

} // namespace nx

#endif // NX_NEXUS3D_H
