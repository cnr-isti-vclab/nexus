#include "nexus_cache.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace nx {
namespace {

using PageKey = std::pair<uint8_t, uint8_t>;

uint64_t checkedMultiply(uint64_t a, uint64_t b, const char *description) {
	if(b && a > std::numeric_limits<uint64_t>::max() / b)
		throw std::length_error(description);
	return a * b;
}

uint64_t geometryBytes(const Nexus3D &model, uint32_t node) {
	const uint64_t vertex_bytes = checkedMultiply(
		model.nodeVertexCount(node), model.header.signature.vertex.vertexSize(),
		"macronode vertex size overflows");
	const uint64_t index_bytes = checkedMultiply(
		model.nodeFaceCount(node), model.header.signature.face.size(),
		"macronode index size overflows");
	if(vertex_bytes > std::numeric_limits<uint64_t>::max() - index_bytes)
		throw std::length_error("macronode geometry size overflows");
	return vertex_bytes + index_bytes;
}

struct TextureLayout {
	uint8_t exponent = 0;
	uint8_t count = 0;
	uint64_t bytes = 0;
};

TextureLayout textureLayout(const Nexus3D &model, uint32_t node) {
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t count = 0;
	if(model.header.version == 5) {
		const Macronode &record = model.nxs5_macronodes.at(node);
		width = record.texture_width;
		height = record.texture_height;
		count = width && height ? model.nxs5_texture_slot_count : 0;
	} else {
		const Node &mesh_node = model.nodes[node];
		std::vector<uint32_t> texture_ids;
		for(uint32_t patch = mesh_node.first_patch; patch < mesh_node.last_patch(); ++patch) {
			const uint32_t texture_id = model.patches[patch].texture;
			if(texture_id != 0xffffffff &&
			   std::find(texture_ids.begin(), texture_ids.end(), texture_id) == texture_ids.end())
				texture_ids.push_back(texture_id);
		}
		if(!texture_ids.empty()) {
			const TextureData &first = model.texturedata[texture_ids.front()];
			width = first.width;
			height = first.height;
			for(uint32_t texture_id : texture_ids) {
				const TextureData &texture = model.texturedata[texture_id];
				if(texture.width != width || texture.height != height)
					throw std::runtime_error(
						"texture maps in one macronode must have matching dimensions");
			}
			count = static_cast<uint32_t>(texture_ids.size());
		}
	}

	if(!width && !height)
		return {};
	if(!width || width != height || (width & (width - 1)))
		throw std::runtime_error("cache textures must be square powers of two");
	if(count > std::numeric_limits<uint8_t>::max())
		throw std::length_error("texture group exceeds uint8_t texture count");

	uint8_t exponent = 0;
	for(uint32_t size = width; size > 1; size >>= 1)
		++exponent;
	const uint64_t layer_bytes = checkedMultiply(
		checkedMultiply(width, width, "texture layer size overflows"),
		4, "texture layer size overflows");
	return {exponent, static_cast<uint8_t>(count),
	        checkedMultiply(layer_bytes, count, "macronode texture size overflows")};
}

uint64_t estimatedRamBytes(const Nexus3D &model, uint32_t node) {
	const uint64_t geometry = geometryBytes(model, node);
	const uint64_t textures = textureLayout(model, node).bytes;
	if(geometry > std::numeric_limits<uint64_t>::max() - textures)
		throw std::length_error("macronode RAM size overflows");
	return geometry + textures;
}

} // namespace

struct NexusCache::ModelCache {
	struct Page {
		CachePageDescription description;
		uint64_t allocated_bytes = 0;
		bool created = false;
		bool create_pending = false;
		bool destroy_pending = false;
		std::vector<uint32_t> slots;
	};

	ModelCacheConfig config;
	std::vector<NodeCacheSnapshot> nodes;
	std::vector<uint64_t> ram_bytes;
	std::map<PageKey, std::vector<std::unique_ptr<Page>>> pages;
	uint32_t next_page_id = 0;
};

struct NexusCache::RegisteredModel {
	std::shared_ptr<Nexus3D> model;
	ModelCache cache;
};

struct NexusCache::PendingUpdate {
	DeviceUpdateType type;
	ModelCacheId model;
	uint32_t node;
	uint32_t page;
	uint64_t reserved_gpu_bytes = 0;
};

NexusCache::NexusCache(uint64_t ram_capacity_bytes, uint64_t gpu_capacity_bytes):
	ram_capacity_bytes(ram_capacity_bytes), gpu_capacity_bytes(gpu_capacity_bytes),
	published_snapshot(std::make_shared<CacheSnapshot>()) {}

NexusCache::~NexusCache() {
	stop();
}

ModelCacheId NexusCache::registerModel(std::shared_ptr<Nexus3D> model,
                                       const ModelCacheConfig &config) {
	if(!model || !model->isReady())
		throw std::invalid_argument("cannot register an unloaded Nexus3D model");
	if(!config.bins_per_page)
		throw std::invalid_argument("model cache page size must be positive");
	if(model->status.size() != model->header.n_nodes ||
	   model->error.size() != model->header.n_nodes)
		throw std::invalid_argument("Nexus3D runtime state does not match its node count");

	uint64_t max_index_bytes = 0;
	uint64_t max_vertex_bytes = 0;
	for(uint32_t node = 0; node + 1 < model->header.n_nodes; ++node) {
		const uint64_t vertex_bytes = checkedMultiply(
			model->nodeVertexCount(node), model->header.signature.vertex.vertexSize(),
			"model vertex page size overflows");
		const uint64_t index_bytes = checkedMultiply(
			model->nodeFaceCount(node), model->header.signature.face.size(),
			"model index page size overflows");
		max_vertex_bytes = std::max(max_vertex_bytes, vertex_bytes);
		max_index_bytes = std::max(max_index_bytes, index_bytes);
		(void)textureLayout(*model, node);
	}

	const uint64_t configured_vertex_bytes = config.max_vertex_bytes_per_node
		? config.max_vertex_bytes_per_node : max_vertex_bytes;
	const uint64_t configured_index_bytes = config.max_index_bytes_per_node
		? config.max_index_bytes_per_node : max_index_bytes;
	if(configured_vertex_bytes < max_vertex_bytes ||
	   configured_index_bytes < max_index_bytes)
		throw std::invalid_argument("configured cache slot size is smaller than model geometry");

	auto registered = std::make_shared<RegisteredModel>();
	registered->model = std::move(model);
	registered->cache.config = config;
	registered->cache.config.max_vertex_bytes_per_node = configured_vertex_bytes;
	registered->cache.config.max_index_bytes_per_node = configured_index_bytes;
	registered->cache.nodes.resize(registered->model->header.n_nodes);
	registered->cache.ram_bytes.resize(registered->model->header.n_nodes, 0);

	ModelCacheId id;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if(stopping)
			throw std::logic_error("cannot register a model while NexusCache is stopping");
		if(next_model_id == InvalidModelCacheId)
			throw std::length_error("model cache ID space is exhausted");
		id = next_model_id++;
		models.emplace(id, registered);
		auto next = std::make_shared<CacheSnapshot>(
			published_snapshot ? *published_snapshot : CacheSnapshot{});
		ModelCacheSnapshot model_snapshot;
		model_snapshot.model = registered->model;
		model_snapshot.nodes = registered->cache.nodes;
		next->models.emplace(id, std::move(model_snapshot));
		published_snapshot = std::move(next);
	}
	return id;
}

void NexusCache::unregisterModel(ModelCacheId model) {
	if(model == InvalidModelCacheId)
		throw std::invalid_argument("invalid model cache ID");
	{
		std::lock_guard<std::mutex> lock(mutex);
		if(!models.count(model))
			throw std::out_of_range("model cache ID is not registered");
		unregister_requests.push_back(model);
	}
	work_available.notify_one();
}

void NexusCache::start() {
	std::lock_guard<std::mutex> lock(mutex);
	if(running)
		return;
	stopping = false;
	worker = std::thread(&NexusCache::run, this);
	running = true;
}

void NexusCache::stop() {
	{
		std::lock_guard<std::mutex> lock(mutex);
		if(!running)
			return;
		stopping = true;
	}
	work_available.notify_all();
	if(worker.joinable())
		worker.join();
	std::lock_guard<std::mutex> lock(mutex);
	running = false;
	stopping = false;
}

bool NexusCache::isRunning() const {
	std::lock_guard<std::mutex> lock(mutex);
	return running;
}

void NexusCache::setRamCapacity(uint64_t bytes) {
	ram_capacity_bytes.store(bytes);
	work_available.notify_one();
}

void NexusCache::setGpuCapacity(uint64_t bytes) {
	gpu_capacity_bytes.store(bytes);
	work_available.notify_one();
}

void NexusCache::submit(CacheFrameRequest request) {
	{
		std::lock_guard<std::mutex> lock(mutex);
		if(stopping)
			throw std::logic_error("cannot submit work while NexusCache is stopping");
		requests.clear();
		requests.push_back(std::move(request));
	}
	work_available.notify_one();
}

std::vector<DeviceUpdate> NexusCache::takeDeviceUpdates() {
	std::vector<DeviceUpdate> result;
	std::lock_guard<std::mutex> lock(mutex);
	result.assign(std::make_move_iterator(device_updates.begin()),
	              std::make_move_iterator(device_updates.end()));
	device_updates.clear();
	return result;
}

void NexusCache::completeDeviceUpdate(DeviceUpdateResult result) {
	if(!result.id)
		throw std::invalid_argument("device update completion ID must be nonzero");
	{
		std::lock_guard<std::mutex> lock(mutex);
		completed_updates.push_back(std::move(result));
	}
	work_available.notify_one();
}

std::vector<std::string> NexusCache::takeErrors() {
	std::vector<std::string> result;
	std::lock_guard<std::mutex> lock(mutex);
	result.assign(std::make_move_iterator(errors.begin()),
	              std::make_move_iterator(errors.end()));
	errors.clear();
	return result;
}

std::shared_ptr<const CacheSnapshot> NexusCache::snapshot() const {
	std::lock_guard<std::mutex> lock(mutex);
	return published_snapshot;
}

uint64_t NexusCache::ramUsed() const {
	std::lock_guard<std::mutex> lock(mutex);
	return ram_used_bytes;
}

uint64_t NexusCache::gpuUsed() const {
	std::lock_guard<std::mutex> lock(mutex);
	return gpu_used_bytes;
}

void NexusCache::enqueueUpdate(DeviceUpdate update, PendingUpdate pending) {
	update.id = next_update_id++;
	auto pending_ptr = std::make_unique<PendingUpdate>(std::move(pending));
	pending_updates.emplace(update.id, std::move(pending_ptr));
	{
		std::lock_guard<std::mutex> lock(mutex);
		device_updates.push_back(std::move(update));
	}
}

void NexusCache::run() {
	while(true) {
		CacheFrameRequest request;
		bool has_request = false;
		std::deque<DeviceUpdateResult> completed;
		std::deque<ModelCacheId> unregister;
		{
			std::unique_lock<std::mutex> lock(mutex);
			work_available.wait(lock, [this] {
				return stopping || !requests.empty() || !completed_updates.empty() ||
				       !unregister_requests.empty();
			});
			if(stopping && requests.empty() && completed_updates.empty() &&
			   unregister_requests.empty())
				break;
			if(!requests.empty()) {
				request = std::move(requests.back());
				requests.clear();
				has_request = true;
			}
			completed.swap(completed_updates);
			unregister.swap(unregister_requests);
		}

		for(DeviceUpdateResult &result : completed) {
			try {
				processCompleted(std::move(result));
			} catch(const std::exception &error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.push_back(error.what());
			} catch(const char *error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.emplace_back(error ? error : "unknown cache worker error");
			}
		}
		for(ModelCacheId model : unregister) {
			try {
				processUnregister(model);
			} catch(const std::exception &error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.push_back(error.what());
			} catch(const char *error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.emplace_back(error ? error : "unknown cache worker error");
			}
		}
		const std::vector<ModelCacheId> unregistering_models(
			unregistering.begin(), unregistering.end());
		for(ModelCacheId model : unregistering_models) {
			try {
				processUnregister(model);
			} catch(const std::exception &error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.push_back(error.what());
			} catch(const char *error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.emplace_back(error ? error : "unknown cache worker error");
			}
		}
		if(has_request) {
			try {
				process(std::move(request));
			} catch(const std::exception &error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.push_back(error.what());
			} catch(const char *error) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.emplace_back(error ? error : "unknown cache worker error");
			}
		}
	}
}

void NexusCache::process(CacheFrameRequest &&request) {
	const uint64_t ram_capacity = ramCapacity();
	const uint64_t gpu_capacity = gpuCapacity();
	struct Candidate {
		ModelCacheId id;
		uint32_t node;
		float priority;
	};
	std::map<std::pair<ModelCacheId, uint32_t>, float> priorities;
	std::set<std::pair<ModelCacheId, uint32_t>> requested_nodes;
	for(const InstanceSelection &selection : request.render) {
		if(selection.model == InvalidModelCacheId)
			throw std::invalid_argument("render selection has an invalid model ID");
		for(uint32_t node : selection.nodes)
			requested_nodes.emplace(selection.model, node);
	}
	for(const ModelLoadRequest &load : request.load) {
		if(load.model == InvalidModelCacheId)
			throw std::invalid_argument("load request has an invalid model ID");
		for(const NodePriority &node : load.nodes) {
			if(!std::isfinite(node.error) || node.error < 0.0f)
				throw std::invalid_argument("node priority must be finite and nonnegative");
			auto &priority = priorities[{load.model, node.node}];
			priority = std::max(priority, node.error);
			requested_nodes.emplace(load.model, node.node);
		}
	}

	std::vector<Candidate> candidates;
	candidates.reserve(priorities.size());
	for(const auto &[key, priority] : priorities)
		candidates.push_back({key.first, key.second, priority});
	std::stable_sort(candidates.begin(), candidates.end(),
		[](const Candidate &a, const Candidate &b) { return a.priority > b.priority; });

	auto evict_ram_node = [&]() {
		std::vector<std::pair<ModelCacheId, std::shared_ptr<RegisteredModel>>> registered_models;
		{
			std::lock_guard<std::mutex> lock(mutex);
			for(const auto &[id, registered] : models)
				registered_models.emplace_back(id, registered);
		}

		RegisteredModel *victim_model = nullptr;
		ModelCacheId victim_model_id = InvalidModelCacheId;
		uint32_t victim_node = InvalidCacheLocation;
		float lowest_priority = std::numeric_limits<float>::max();
		for(const auto &[model_id, registered] : registered_models) {
			if(unregistering.count(model_id))
				continue;
			for(uint32_t node = 0; node < registered->cache.nodes.size(); ++node) {
				const NodeCacheSnapshot &state = registered->cache.nodes[node];
				if(!registered->cache.ram_bytes[node] ||
				   (state.status != NodeStatus::ResidentRAM &&
				    state.status != NodeStatus::ResidentGPU) ||
				   registered->model->nodedata[node].vbo ||
				   requested_nodes.count({model_id, node}))
					continue;
				const float priority = registered->model->nodeError(node);
				if(priority < lowest_priority) {
					lowest_priority = priority;
					victim_model = registered.get();
					victim_model_id = model_id;
					victim_node = node;
				}
			}
		}
		if(!victim_model)
			return false;

		Nexus3D &model = *victim_model->model;
		NodeCacheSnapshot &state = victim_model->cache.nodes[victim_node];
		model.dropRam(victim_node);
		{
			std::lock_guard<std::mutex> lock(mutex);
			ram_used_bytes -= std::min(
				ram_used_bytes, victim_model->cache.ram_bytes[victim_node]);
		}
		victim_model->cache.ram_bytes[victim_node] = 0;
		if(state.status != NodeStatus::ResidentGPU) {
			if(state.page != InvalidCacheLocation) {
				for(auto &[key, pages] : victim_model->cache.pages) {
					(void)key;
					for(const auto &page : pages) {
						if(page->description.id == state.page &&
						   state.slot < page->slots.size())
							page->slots[state.slot] = InvalidCacheLocation;
					}
				}
			}
			state.status = NodeStatus::Unloaded;
			state.page = InvalidCacheLocation;
			state.slot = InvalidCacheLocation;
			model.status[victim_node] = NodeStatus::Unloaded;
		}
		return true;
	};

	for(const Candidate &candidate : candidates) {
		std::shared_ptr<RegisteredModel> registered;
		{
			std::lock_guard<std::mutex> lock(mutex);
			auto it = models.find(candidate.id);
			if(it == models.end())
				throw std::out_of_range("load request references an unregistered model");
			registered = it->second;
		}
		if(unregistering.count(candidate.id))
			continue;
		Nexus3D &model = *registered->model;
		ModelCache &cache = registered->cache;
		if(candidate.node + 1 >= model.header.n_nodes)
			throw std::out_of_range("load request references an invalid macronode");
		model.setError(candidate.node, candidate.priority);

		NodeCacheSnapshot &node_state = cache.nodes[candidate.node];
		if(node_state.status == NodeStatus::ResidentGPU ||
		   node_state.status == NodeStatus::LoadingGPU)
			continue;
		if(node_state.status == NodeStatus::ResidentRAM &&
		   node_state.page != InvalidCacheLocation &&
		   node_state.slot != InvalidCacheLocation) {
			for(auto &[page_key, page_list] : cache.pages) {
				(void)page_key;
				for(const auto &candidate_page : page_list) {
					if(candidate_page->description.id != node_state.page ||
					   !candidate_page->created)
						continue;
					node_state.status = NodeStatus::LoadingGPU;
					model.status[candidate.node] = NodeStatus::LoadingGPU;
					DeviceUpdate update;
					update.type = DeviceUpdateType::UploadNode;
					update.model = candidate.id;
					update.node = candidate.node;
					update.page = candidate_page->description;
					update.slot = node_state.slot;
					update.source = registered->model;
					enqueueUpdate(std::move(update), {
						DeviceUpdateType::UploadNode, candidate.id,
						candidate.node, candidate_page->description.id, 0
					});
					break;
				}
			}
			continue;
		}
		if(node_state.status == NodeStatus::Unloaded) {
			const uint64_t estimate = estimatedRamBytes(model, candidate.node);
			if(estimate > ram_capacity)
				continue;
			while(ramUsed() > ram_capacity - estimate)
				if(!evict_ram_node())
					break;
			if(ramUsed() > ram_capacity - estimate)
				continue;
			model.status[candidate.node] = NodeStatus::LoadingRAM;
			try {
				const uint64_t actual = model.loadRam(candidate.node);
				if(actual > ram_capacity ||
				   ramUsed() > ram_capacity - actual) {
					model.dropRam(candidate.node);
					model.status[candidate.node] = NodeStatus::Unloaded;
					continue;
				}
				cache.ram_bytes[candidate.node] = actual;
				{
					std::lock_guard<std::mutex> lock(mutex);
					ram_used_bytes += actual;
				}
				node_state.status = NodeStatus::ResidentRAM;
				model.status[candidate.node] = NodeStatus::ResidentRAM;
			} catch(...) {
				model.status[candidate.node] = NodeStatus::Unloaded;
				throw;
			}
		}

		const TextureLayout layout = textureLayout(model, candidate.node);
		const PageKey key{layout.exponent, layout.count};
		auto &pages = cache.pages[key];
		ModelCache::Page *page = nullptr;
		uint32_t slot = InvalidCacheLocation;
		for(const auto &candidate_page : pages) {
			for(uint32_t i = 0; i < candidate_page->slots.size(); ++i) {
				if(candidate_page->slots[i] == InvalidCacheLocation) {
					page = candidate_page.get();
					slot = i;
					break;
				}
			}
			if(page)
				break;
		}

		if(!page) {
			if(cache.next_page_id == InvalidCacheLocation)
				throw std::length_error("model cache page ID space is exhausted");
			const uint64_t texture_bytes_per_slot =
				checkedMultiply(checkedMultiply(uint64_t{1} << layout.exponent,
				                               uint64_t{1} << layout.exponent,
				                               "GPU texture page size overflows"),
				                static_cast<uint64_t>(layout.count) * 4,
				                "GPU texture page size overflows");
			uint64_t bytes_per_slot = cache.config.max_index_bytes_per_node;
			if(bytes_per_slot > std::numeric_limits<uint64_t>::max() -
			   cache.config.max_vertex_bytes_per_node)
				throw std::length_error("GPU page slot size overflows");
			bytes_per_slot += cache.config.max_vertex_bytes_per_node;
			if(bytes_per_slot > std::numeric_limits<uint64_t>::max() - texture_bytes_per_slot)
				throw std::length_error("GPU page slot size overflows");
			bytes_per_slot += texture_bytes_per_slot;
			const uint64_t used_gpu = gpuUsed();
			const uint64_t available = used_gpu < gpu_capacity
				? gpu_capacity - used_gpu : 0;
			if(!bytes_per_slot || available < bytes_per_slot)
				continue;
			const uint32_t page_capacity = static_cast<uint32_t>(std::min<uint64_t>(
				cache.config.bins_per_page, available / bytes_per_slot));
			const uint64_t allocation = checkedMultiply(
				page_capacity, bytes_per_slot, "GPU page allocation size overflows");

			auto new_page = std::make_unique<ModelCache::Page>();
			new_page->description = {
				cache.next_page_id++, page_capacity,
				cache.config.max_index_bytes_per_node,
				cache.config.max_vertex_bytes_per_node,
				layout.exponent, layout.count
			};
			new_page->allocated_bytes = allocation;
			new_page->create_pending = true;
			new_page->slots.assign(page_capacity, InvalidCacheLocation);
			page = new_page.get();
			pages.push_back(std::move(new_page));
			slot = 0;
			{
				std::lock_guard<std::mutex> lock(mutex);
				gpu_used_bytes += allocation;
			}
			DeviceUpdate update;
			update.type = DeviceUpdateType::CreatePage;
			update.model = candidate.id;
			update.page = page->description;
			update.source = registered->model;
			enqueueUpdate(std::move(update), {
				DeviceUpdateType::CreatePage, candidate.id,
				InvalidCacheLocation, page->description.id, allocation
			});
		}

		page->slots[slot] = candidate.node;
		node_state.page = page->description.id;
		node_state.slot = slot;
		node_state.status = NodeStatus::ResidentRAM;
		model.status[candidate.node] = NodeStatus::ResidentRAM;
		if(page->created) {
			node_state.status = NodeStatus::LoadingGPU;
			model.status[candidate.node] = NodeStatus::LoadingGPU;
			DeviceUpdate update;
			update.type = DeviceUpdateType::UploadNode;
			update.model = candidate.id;
			update.node = candidate.node;
			update.page = page->description;
			update.slot = slot;
			update.source = registered->model;
			enqueueUpdate(std::move(update), {
				DeviceUpdateType::UploadNode, candidate.id,
				candidate.node, page->description.id, 0
			});
		}
	}
	publishSnapshot(request.generation);
}

void NexusCache::processCompleted(DeviceUpdateResult result) {
	auto it = pending_updates.find(result.id);
	if(it == pending_updates.end())
		throw std::out_of_range("completion references an unknown device update");
	const PendingUpdate pending = *it->second;
	pending_updates.erase(it);

	std::shared_ptr<RegisteredModel> registered;
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto model_it = models.find(pending.model);
		if(model_it != models.end())
			registered = model_it->second;
	}

	if(!registered) {
		if(pending.type == DeviceUpdateType::CreatePage && result.succeeded) {
			DeviceUpdate destroy;
			destroy.type = DeviceUpdateType::DestroyPage;
			destroy.model = pending.model;
			destroy.page.id = pending.page;
			enqueueUpdate(std::move(destroy), {
				DeviceUpdateType::DestroyPage, pending.model,
				InvalidCacheLocation, pending.page, pending.reserved_gpu_bytes
			});
		} else if(pending.type == DeviceUpdateType::DestroyPage && result.succeeded) {
			std::lock_guard<std::mutex> lock(mutex);
			gpu_used_bytes -= std::min(gpu_used_bytes, pending.reserved_gpu_bytes);
		}
		return;
	}

	ModelCache &cache = registered->cache;
	auto find_page = [&]() -> ModelCache::Page * {
		for(auto &[key, pages] : cache.pages) {
			(void)key;
			for(const auto &page : pages)
				if(page->description.id == pending.page)
					return page.get();
		}
		return nullptr;
	};
	ModelCache::Page *page = find_page();
	if(pending.type == DeviceUpdateType::CreatePage) {
		if(!page)
			return;
		page->create_pending = false;
		if(!result.succeeded) {
			{
				std::lock_guard<std::mutex> lock(mutex);
				gpu_used_bytes -= std::min(gpu_used_bytes, pending.reserved_gpu_bytes);
			}
			for(uint32_t node : page->slots) {
				if(node == InvalidCacheLocation)
					continue;
				cache.nodes[node].status = NodeStatus::ResidentRAM;
				cache.nodes[node].page = InvalidCacheLocation;
				cache.nodes[node].slot = InvalidCacheLocation;
				registered->model->status[node] = NodeStatus::ResidentRAM;
			}
			for(auto &[key, pages] : cache.pages) {
				(void)key;
				pages.erase(std::remove_if(pages.begin(), pages.end(),
					[page](const std::unique_ptr<ModelCache::Page> &candidate) {
						return candidate.get() == page;
					}), pages.end());
			}
			if(!result.error.empty()) {
				std::lock_guard<std::mutex> lock(mutex);
				errors.push_back(result.error);
			}
			publishSnapshot(0);
			return;
		}
		page->created = true;
		if(unregistering.count(pending.model))
			return;
		for(uint32_t slot = 0; slot < page->slots.size(); ++slot) {
			const uint32_t node = page->slots[slot];
			if(node == InvalidCacheLocation)
				continue;
			cache.nodes[node].status = NodeStatus::LoadingGPU;
			registered->model->status[node] = NodeStatus::LoadingGPU;
			DeviceUpdate upload;
			upload.type = DeviceUpdateType::UploadNode;
			upload.model = pending.model;
			upload.node = node;
			upload.page = page->description;
			upload.slot = slot;
			upload.source = registered->model;
			enqueueUpdate(std::move(upload), {
				DeviceUpdateType::UploadNode, pending.model, node,
				page->description.id, 0
			});
		}
	} else if(pending.type == DeviceUpdateType::UploadNode) {
		if(pending.node >= cache.nodes.size())
			throw std::out_of_range("upload completion node is out of range");
		cache.nodes[pending.node].status =
			result.succeeded ? NodeStatus::ResidentGPU : NodeStatus::ResidentRAM;
		registered->model->status[pending.node] = cache.nodes[pending.node].status;
		if(!result.succeeded && !result.error.empty()) {
			std::lock_guard<std::mutex> lock(mutex);
			errors.push_back(result.error);
		}
	} else if(pending.type == DeviceUpdateType::DestroyPage && result.succeeded) {
		{
			std::lock_guard<std::mutex> lock(mutex);
			gpu_used_bytes -= std::min(gpu_used_bytes, pending.reserved_gpu_bytes);
		}
		for(auto &[key, pages] : cache.pages) {
			(void)key;
			pages.erase(std::remove_if(pages.begin(), pages.end(),
				[page](const std::unique_ptr<ModelCache::Page> &candidate) {
					return candidate.get() == page;
				}), pages.end());
		}
	} else if(pending.type == DeviceUpdateType::DestroyPage && !result.succeeded) {
		if(page)
			page->destroy_pending = false;
		unregistering.erase(pending.model);
		if(!result.error.empty()) {
			std::lock_guard<std::mutex> lock(mutex);
			errors.push_back(result.error);
		}
	}
	publishSnapshot(0);
}

void NexusCache::processUnregister(ModelCacheId model_id) {
	unregistering.insert(model_id);
	std::shared_ptr<RegisteredModel> registered;
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto it = models.find(model_id);
		if(it == models.end()) {
			unregistering.erase(model_id);
			return;
		}
		registered = it->second;
	}
	for(const auto &[id, pending] : pending_updates) {
		(void)id;
		if(pending->model == model_id)
			return;
	}

	for(auto &[key, pages] : registered->cache.pages) {
		(void)key;
		for(const auto &page : pages) {
			if(!page->created || page->destroy_pending)
				continue;
			page->destroy_pending = true;
			DeviceUpdate update;
			update.type = DeviceUpdateType::DestroyPage;
			update.model = model_id;
			update.page = page->description;
			update.source = registered->model;
			enqueueUpdate(std::move(update), {
				DeviceUpdateType::DestroyPage, model_id,
				InvalidCacheLocation, page->description.id, page->allocated_bytes
			});
		}
	}
	for(const auto &[id, pending] : pending_updates) {
		(void)id;
		if(pending->model == model_id)
			return;
	}
	for(const auto &[key, pages] : registered->cache.pages) {
		(void)key;
		if(!pages.empty())
			return;
	}

	for(uint32_t node = 0; node < registered->cache.nodes.size(); ++node) {
		if(registered->cache.ram_bytes[node]) {
			if(registered->model->nodedata[node].memory) {
				if(registered->model->nodedata[node].vbo)
					throw std::logic_error("cannot unregister a model with live legacy GPU buffers");
				registered->model->dropRam(node);
			}
			{
				std::lock_guard<std::mutex> lock(mutex);
				ram_used_bytes -= std::min(ram_used_bytes, registered->cache.ram_bytes[node]);
			}
		}
	}
	{
		std::lock_guard<std::mutex> lock(mutex);
		models.erase(model_id);
	}
	unregistering.erase(model_id);
	publishSnapshot(0);
}

void NexusCache::publishSnapshot(uint64_t generation) {
	auto next = std::make_shared<CacheSnapshot>();
	{
		std::lock_guard<std::mutex> lock(mutex);
		next->generation = published_snapshot
			? std::max(generation, published_snapshot->generation) : generation;
		for(const auto &[id, registered] : models) {
			ModelCacheSnapshot model_snapshot;
			model_snapshot.model = registered->model;
			model_snapshot.nodes = registered->cache.nodes;
			for(const auto &[key, pages] : registered->cache.pages) {
				(void)key;
				for(const auto &page : pages)
					model_snapshot.pages.push_back(page->description);
			}
			next->models.emplace(id, std::move(model_snapshot));
		}
		published_snapshot = std::move(next);
	}
}

} // namespace nx
