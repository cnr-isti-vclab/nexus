#ifndef NX_NEXUS_CACHE_H
#define NX_NEXUS_CACHE_H

#include "nexus3d.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace nx {

using ModelCacheId = uint64_t;
constexpr ModelCacheId InvalidModelCacheId = 0;
constexpr uint32_t InvalidCacheLocation = 0xffffffffu;

struct NodePriority {
	uint32_t node = 0;
	float error = 0.0f;
};

struct InstanceSelection {
	ModelCacheId model = InvalidModelCacheId;
	uint64_t instance = 0;
	std::vector<uint32_t> nodes;
};

struct ModelLoadRequest {
	ModelCacheId model = InvalidModelCacheId;
	std::vector<NodePriority> nodes;
};

struct CacheFrameRequest {
	uint64_t generation = 0;
	std::vector<InstanceSelection> render;
	std::vector<ModelLoadRequest> load;
};

struct ModelCacheConfig {
	uint32_t bins_per_page = 64;
	uint64_t max_index_bytes_per_node = 0;
	uint64_t max_vertex_bytes_per_node = 0;
};

struct NodeCacheSnapshot {
	NodeStatus status = NodeStatus::Unloaded;
	uint32_t page = InvalidCacheLocation;
	uint32_t slot = InvalidCacheLocation;
};

struct CachePageDescription {
	uint32_t id = InvalidCacheLocation;
	uint32_t capacity = 0;
	uint64_t index_bytes_per_node = 0;
	uint64_t vertex_bytes_per_node = 0;
	uint8_t texture_size_exponent = 0;
	uint8_t texture_count = 0;
};

struct ModelCacheSnapshot {
	std::shared_ptr<const Nexus3D> model;
	std::vector<NodeCacheSnapshot> nodes;
};

struct CacheSnapshot {
	uint64_t generation = 0;
	std::unordered_map<ModelCacheId, ModelCacheSnapshot> models;
};

enum class DeviceUpdateType : uint8_t {
	CreatePage,
	UploadNode,
	DropNode,
	DestroyPage
};

struct DeviceUpdate {
	uint64_t id = 0;
	DeviceUpdateType type = DeviceUpdateType::CreatePage;
	ModelCacheId model = InvalidModelCacheId;
	uint32_t node = InvalidCacheLocation;
	uint32_t slot = InvalidCacheLocation;
	CachePageDescription page;
	std::shared_ptr<const Nexus3D> source;
};

struct DeviceUpdateResult {
	uint64_t id = 0;
	bool succeeded = false;
	std::string error;
};

class NexusCache {
public:
	NexusCache(uint64_t ram_capacity_bytes, uint64_t gpu_capacity_bytes);
	~NexusCache();

	NexusCache(const NexusCache &) = delete;
	NexusCache &operator=(const NexusCache &) = delete;

	ModelCacheId registerModel(std::shared_ptr<Nexus3D> model,
	                          const ModelCacheConfig &config = {});
	void unregisterModel(ModelCacheId model);

	void start();
	void stop();
	bool isRunning() const;

	void submit(CacheFrameRequest request);
	std::vector<DeviceUpdate> takeDeviceUpdates();
	void completeDeviceUpdate(DeviceUpdateResult result);
	std::shared_ptr<const CacheSnapshot> snapshot() const;

	uint64_t ramCapacity() const { return ram_capacity_bytes; }
	uint64_t gpuCapacity() const { return gpu_capacity_bytes; }

private:
	struct ModelCache;
	struct RegisteredModel;

	void run();
	void process(CacheFrameRequest &&request);

	uint64_t ram_capacity_bytes;
	uint64_t gpu_capacity_bytes;
	ModelCacheId next_model_id = 1;
	uint64_t next_update_id = 1;
	bool running = false;
	bool stopping = false;

	std::map<ModelCacheId, std::unique_ptr<RegisteredModel>> models;
	std::deque<CacheFrameRequest> requests;
	std::deque<DeviceUpdate> device_updates;
	std::deque<DeviceUpdateResult> completed_updates;
	std::shared_ptr<const CacheSnapshot> published_snapshot;

	mutable std::mutex mutex;
	std::condition_variable work_available;
	std::thread worker;
};

} // namespace nx

#endif // NX_NEXUS_CACHE_H
