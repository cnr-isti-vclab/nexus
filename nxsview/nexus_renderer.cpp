#include "nexus_renderer.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace nx {
namespace {

uint64_t checkedMultiply(uint64_t a, uint64_t b, const char *message) {
	if(b && a > std::numeric_limits<uint64_t>::max() / b)
		throw std::length_error(message);
	return a * b;
}

uint64_t checkedAdd(uint64_t a, uint64_t b, const char *message) {
	if(a > std::numeric_limits<uint64_t>::max() - b)
		throw std::length_error(message);
	return a + b;
}

} // namespace

RenderCommandList NexusRenderer::collect(const CacheFrameRequest &request,
                                        const CacheSnapshot &cache,
                                        const RenderSettings &settings) const {
	RenderCommandList commands;
	commands.generation = request.generation;

	using BatchKey = std::tuple<ModelCacheId, uint64_t, uint32_t>;
	std::map<BatchKey, size_t> batch_indices;
	for(const InstanceSelection &selection : request.render) {
		if(selection.model == InvalidModelCacheId)
			throw std::invalid_argument("render selection has an invalid model ID");
		auto model_it = cache.models.find(selection.model);
		if(model_it == cache.models.end() || !model_it->second.model)
			throw std::out_of_range("render selection references a model missing from the cache snapshot");

		const ModelCacheSnapshot &model_snapshot = model_it->second;
		const Nexus3D &model = *model_snapshot.model;
		const RenderOptions render_options = settings.optionsFor(model.header.signature);
		const uint32_t node_count = model.header.n_nodes;
		if(model_snapshot.nodes.size() != node_count || !node_count)
			throw std::logic_error("cache snapshot node table does not match the model");
		const uint32_t sink = node_count - 1;
		std::vector<bool> selected(node_count, false);
		for(uint32_t node : selection.nodes) {
			if(node >= sink)
				throw std::out_of_range("render selection contains an invalid macronode");
			selected[node] = true;
		}

		std::map<uint32_t, const CachePageDescription *> page_by_id;
		for(const CachePageDescription &page : model_snapshot.pages) {
			if(page.id == InvalidCacheLocation || !page.capacity ||
			   !page_by_id.emplace(page.id, &page).second)
				throw std::logic_error("cache snapshot contains an invalid or duplicate page");
		}
		auto batch_for = [&](uint32_t page) -> RenderPageBatch & {
			const BatchKey key{selection.model, selection.instance, page};
			auto [it, inserted] =
				batch_indices.emplace(key, commands.pages.size());
			if(inserted) {
				RenderPageBatch batch;
				batch.model = selection.model;
				batch.instance = selection.instance;
				batch.page = page;
				commands.pages.push_back(std::move(batch));
			}
			return commands.pages[it->second];
		};

		std::set<uint32_t> visited;
		std::function<void(uint32_t)> emit_node = [&](uint32_t node_index) {
			if(node_index >= sink || !visited.insert(node_index).second)
				return;
			const NodeCacheSnapshot &node_state = model_snapshot.nodes[node_index];
			if(node_state.status != NodeStatus::ResidentGPU) {
				const Node &missing_node = model.nodes[node_index];
				for(uint32_t patch = missing_node.first_patch;
				    patch < missing_node.last_patch(); ++patch) {
					const uint32_t child = model.patches[patch].node;
					if(child >= node_count)
						throw std::out_of_range("model patch references an invalid macronode");
					if(child < sink && selected[child])
						emit_node(child);
				}
				return;
			}
			if(node_state.page == InvalidCacheLocation ||
			   node_state.slot == InvalidCacheLocation)
				throw std::logic_error("GPU-resident node has no cache page location");
			auto page_it = page_by_id.find(node_state.page);
			if(page_it == page_by_id.end() || node_state.slot >= page_it->second->capacity)
				throw std::logic_error("GPU-resident node references an invalid page slot");
			const CachePageDescription &page = *page_it->second;

			const uint64_t vertex_stride = model.header.signature.vertex.vertexSize();
			if(!vertex_stride || page.vertex_bytes_per_node % vertex_stride)
				throw std::logic_error("page vertex slot size is not vertex-aligned");
			if(page.index_bytes_per_node % sizeof(uint16_t))
				throw std::logic_error("page index slot size is not index-aligned");
			const uint64_t base_vertex = checkedMultiply(
				node_state.slot,
				vertex_stride ? page.vertex_bytes_per_node / vertex_stride : 0,
				"render base vertex overflows");
			if(base_vertex > static_cast<uint64_t>(std::numeric_limits<int32_t>::max()))
				throw std::length_error("render base vertex exceeds int32_t");
			const uint64_t first_index_in_slot = checkedMultiply(
				node_state.slot, page.index_bytes_per_node / sizeof(uint16_t),
				"render index offset overflows");

			const Node &mesh_node = model.nodes[node_index];
			std::vector<uint32_t> texture_ids;
			if(page.texture_count && model.header.version != 5) {
				for(uint32_t patch_index = mesh_node.first_patch;
				    patch_index < mesh_node.last_patch(); ++patch_index) {
					const uint32_t texture = model.patches[patch_index].texture;
					if(texture != 0xffffffff &&
					   std::find(texture_ids.begin(), texture_ids.end(), texture) ==
						   texture_ids.end())
						texture_ids.push_back(texture);
				}
			}
			if(!render_options.draw_triangles) {
				RenderInterval interval;
				interval.node = node_index;
				interval.vertex_count = model.nodeVertexCount(node_index);
				interval.base_vertex = static_cast<int32_t>(base_vertex);
				batch_for(page.id).intervals.push_back(interval);
				for(uint32_t patch_index = mesh_node.first_patch;
				    patch_index < mesh_node.last_patch(); ++patch_index) {
					const uint32_t child = model.patches[patch_index].node;
					if(child >= node_count)
						throw std::out_of_range("model patch references an invalid macronode");
					if(child < sink && selected[child] &&
					   model_snapshot.nodes[child].status == NodeStatus::ResidentGPU)
						emit_node(child);
				}
				return;
			}

			uint32_t triangle_offset = 0;
			for(uint32_t patch_index = mesh_node.first_patch;
			    patch_index < mesh_node.last_patch(); ++patch_index) {
				const Patch &patch = model.patches[patch_index];
				const uint32_t end = patch.triangle_offset;
				if(end < triangle_offset)
					throw std::logic_error("patch triangle offsets are not monotonic");
				if(patch.node >= node_count)
					throw std::out_of_range("model patch references an invalid macronode");
				const bool descend = patch.node < sink &&
					selected[patch.node] &&
					model_snapshot.nodes[patch.node].status == NodeStatus::ResidentGPU;
				if(!descend && end > triangle_offset) {
					const uint64_t local_first_index =
						static_cast<uint64_t>(triangle_offset) * 3;
					const uint64_t index_count =
						static_cast<uint64_t>(end - triangle_offset) * 3;
					const uint64_t first_index = checkedAdd(
						first_index_in_slot, local_first_index,
						"render index offset overflows");
					if(first_index > std::numeric_limits<uint32_t>::max() ||
					   index_count > std::numeric_limits<uint32_t>::max())
						throw std::length_error("render index interval exceeds uint32_t");

					RenderInterval interval;
					interval.node = node_index;
					interval.first_index = static_cast<uint32_t>(first_index);
					interval.index_count = static_cast<uint32_t>(index_count);
					interval.base_vertex = static_cast<int32_t>(base_vertex);
					if(patch.texture != 0xffffffff) {
						interval.texture = patch.texture;
						if(page.texture_count) {
							uint32_t map_index = InvalidCacheLocation;
							if(model.header.version == 5) {
								if(model.nxs5_base_color_slot >= 0)
									map_index = static_cast<uint32_t>(
										model.nxs5_base_color_slot);
							} else {
								auto texture_it = std::find(
									texture_ids.begin(), texture_ids.end(), patch.texture);
								if(texture_it != texture_ids.end())
									map_index = static_cast<uint32_t>(
										texture_it - texture_ids.begin());
							}
							if(map_index != InvalidCacheLocation) {
								if(map_index >= page.texture_count)
									throw std::logic_error(
										"patch texture map exceeds the cache page layout");
								const uint64_t layer = checkedAdd(
									checkedMultiply(node_state.slot, page.texture_count,
									               "render texture layer overflows"),
									map_index, "render texture layer overflows");
								if(layer >= static_cast<uint64_t>(page.capacity) *
								                page.texture_count ||
								   layer > std::numeric_limits<uint32_t>::max())
									throw std::length_error(
										"render texture layer exceeds uint32_t");
								interval.texture_layer = static_cast<uint32_t>(layer);
							}
						}
					}
					batch_for(page.id).intervals.push_back(interval);
				}
				if(descend)
					emit_node(patch.node);
				triangle_offset = end;
			}
		};

		for(uint32_t root = 0; root < model.nroots; ++root)
			if(selected[root])
				emit_node(root);
	}

	return commands;
}

} // namespace nx
