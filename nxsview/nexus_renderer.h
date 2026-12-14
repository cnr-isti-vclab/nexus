#ifndef NX_NEXUS_RENDERER_H
#define NX_NEXUS_RENDERER_H

#include "nexus_cache.h"

#include <cstdint>
#include <vector>

namespace nx {

struct RenderInterval {
	uint32_t first_index = 0;
	uint32_t index_count = 0;
	int32_t base_vertex = 0;
	uint32_t texture_layer = InvalidCacheLocation;
};

struct RenderPageBatch {
	ModelCacheId model = InvalidModelCacheId;
	uint64_t instance = 0;
	uint32_t page = InvalidCacheLocation;
	std::vector<RenderInterval> intervals;
};

struct RenderCommandList {
	uint64_t generation = 0;
	std::vector<RenderPageBatch> pages;
};

class NexusRenderer {
public:
	RenderCommandList collect(const CacheFrameRequest &request,
	                          const CacheSnapshot &cache) const;
};

} // namespace nx

#endif // NX_NEXUS_RENDERER_H
