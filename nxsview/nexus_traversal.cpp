#include "nexus_traversal.h"

#include <algorithm>
#include <stdexcept>

namespace nx {

InstanceDemand NexusTraversal::select(Nexus3D &model, ModelCacheId model_id,
                                      uint64_t instance_id,
                                      const RenderSettings &settings) {
	if(!model.isReady())
		throw std::invalid_argument("cannot traverse an unloaded Nexus3D model");
	if(model_id == InvalidModelCacheId)
		throw std::invalid_argument("cannot traverse a model without a cache ID");

	current_model = &model;
	current_settings = &settings;
	selected_primitives = 0;
	instance_error = 0.0f;
	node_priorities.assign(model.header.n_nodes, 0.0f);
	metric.culling = settings.frustum_culling;
	options = settings.optionsFor(model.header.signature);
	try {
		Traversal::traverse(&model);
	} catch(...) {
		current_model = nullptr;
		current_settings = nullptr;
		throw;
	}

	InstanceDemand demand;
	demand.render.model = model_id;
	demand.render.instance = instance_id;
	for(uint32_t node = 0; node < selected.size(); ++node) {
		if(!selected[node])
			continue;
		demand.render.nodes.push_back(node);
		demand.load.push_back({node, node_priorities[node]});
	}
	current_model = nullptr;
	current_settings = nullptr;
	return demand;
}

float NexusTraversal::nodeError(uint32_t node, bool &visible) {
	if(!current_model || !current_model->header.n_nodes ||
	   node >= current_model->header.n_nodes - 1)
		throw std::out_of_range("Nexus traversal node index is invalid");
	return metric.getError(current_model->nodes[node].sphere,
	                       current_model->nodes[node].error, visible);
}

Traversal::Action NexusTraversal::expand(HeapNode node) {
	if(!current_model || !current_settings)
		throw std::logic_error("Nexus traversal has no active model");
	const bool root = node.node < current_model->nroots;
	if(current_settings->frustum_culling && !node.visible)
		return BLOCK;
	if(!root && node.error < current_settings->target_error)
		return BLOCK;
	if(current_settings->max_rendered &&
	   selected_primitives >= current_settings->max_rendered)
		return BLOCK;

	node_priorities[node.node] = std::max(node_priorities[node.node], node.error);
	instance_error = std::max(instance_error, node.error);
	if(node.visible) {
		const uint64_t primitives = options.draw_triangles
			? current_model->nodeFaceCount(node.node)
			: current_model->nodeVertexCount(node.node);
		selected_primitives += primitives;
	}
	return EXPAND;
}

} // namespace nx
