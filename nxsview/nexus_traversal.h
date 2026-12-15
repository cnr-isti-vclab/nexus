#ifndef NX_NEXUS_TRAVERSAL_H
#define NX_NEXUS_TRAVERSAL_H

#include "metric.h"
#include "nexus_cache.h"
#include "render_options.h"

#include "../src/core/traversal.h"

namespace nx {

struct InstanceDemand {
	InstanceSelection render;
	std::vector<NodePriority> load;
};

class NexusTraversal : public Traversal {
public:
	Metric metric;
	RenderOptions options;
	float instance_error = 0.0f;

	InstanceDemand select(Nexus3D &model, ModelCacheId model_id,
	                      uint64_t instance_id,
	                      const RenderSettings &settings);
	float nodeError(uint32_t node, bool &visible) override;
	Action expand(HeapNode node) override;

private:
	Nexus3D *current_model = nullptr;
	const RenderSettings *current_settings = nullptr;
	uint64_t selected_primitives = 0;
	std::vector<float> node_priorities;
};

} // namespace nx

#endif // NX_NEXUS_TRAVERSAL_H
