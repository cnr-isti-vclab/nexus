#ifndef NX_NEXUS_CACHE_H
#define NX_NEXUS_CACHE_H

#include "nexus3d.h"

#include <condition_variable>
#include <cstdint>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace nx {

using ModelCacheId = uint32_t;
constexpr ModelCacheId InvalidModelCacheId = 0;
constexpr uint32_t InvalidCacheLocation = 0xffffffffu;

struct NodePriority {
	uint32_t node = 0;
	float error = 0.0f;
};

// Per-instance macronode cut selected for rendering.
struct InstanceSelection {
	ModelCacheId model = InvalidModelCacheId;
	uint64_t instance = 0;
	std::vector<uint32_t> nodes;
};

// Per-model macronodes requested for cache residency, merged across instances.
struct ModelLoadRequest {
	ModelCacheId model = InvalidModelCacheId;
	std::vector<NodePriority> nodes;
};

// All render selections and load requests for one traversal generation.
struct CacheFrameRequest {
	uint64_t generation = 0;
	std::vector<InstanceSelection> render;
	std::vector<ModelLoadRequest> load;
};

// Page sizing parameters used to create a model's cache on registration.
struct ModelCacheConfig {
	uint32_t bins_per_page = 64;
	uint64_t max_index_bytes_per_node = 0;
	uint64_t max_vertex_bytes_per_node = 0;
};

// Published cache residency and page-slot location for one macronode.
struct NodeCacheSnapshot {
	NodeStatus status = NodeStatus::Unloaded;
	uint32_t page = InvalidCacheLocation;
	uint32_t slot = InvalidCacheLocation;
};

// Description of one geometry/texture page allocation.
struct CachePageDescription {
	uint32_t id = InvalidCacheLocation;
	uint32_t capacity = 0;
	uint64_t index_bytes_per_node = 0;
	uint64_t vertex_bytes_per_node = 0;
	uint8_t texture_size_exponent = 0;
	uint8_t texture_count = 0;
};

// Immutable residency snapshot for one registered model.
struct ModelCacheSnapshot {
	std::shared_ptr<const Nexus3D> model;
	std::vector<NodeCacheSnapshot> nodes;
	std::vector<CachePageDescription> pages;
};

// Immutable residency state published for rendering.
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

// Platform-neutral description of a cache operation to execute on the device.
struct DeviceUpdate {
	uint64_t id = 0;
	DeviceUpdateType type = DeviceUpdateType::CreatePage;
	ModelCacheId model = InvalidModelCacheId;
	uint32_t node = InvalidCacheLocation;
	uint32_t slot = InvalidCacheLocation;
	CachePageDescription page;
	std::shared_ptr<const Nexus3D> source;
};

// Completion report for a device update.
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
	std::vector<std::string> takeErrors();
	std::shared_ptr<const CacheSnapshot> snapshot() const;

	uint64_t ramCapacity() const { return ram_capacity_bytes; }
	uint64_t gpuCapacity() const { return gpu_capacity_bytes; }
	void setRamCapacity(uint64_t bytes);
	void setGpuCapacity(uint64_t bytes);
	uint64_t ramUsed() const;
	uint64_t gpuUsed() const;

private:
	struct ModelCache;
	struct RegisteredModel;
	struct PendingUpdate;

	void run();
	void process(CacheFrameRequest &&request);
	void processCompleted(DeviceUpdateResult result);
	void processUnregister(ModelCacheId model);
	void publishSnapshot(uint64_t generation);
	void enqueueUpdate(DeviceUpdate update, PendingUpdate pending);

	std::atomic<uint64_t> ram_capacity_bytes;
	std::atomic<uint64_t> gpu_capacity_bytes;
	uint64_t ram_used_bytes = 0;
	uint64_t gpu_used_bytes = 0;
	ModelCacheId next_model_id = 1;
	uint64_t next_update_id = 1;
	bool running = false;
	bool stopping = false;

	std::map<ModelCacheId, std::shared_ptr<RegisteredModel>> models;
	std::deque<CacheFrameRequest> requests;
	std::deque<ModelCacheId> unregister_requests;
	std::deque<DeviceUpdate> device_updates;
	std::deque<DeviceUpdateResult> completed_updates;
	std::deque<std::string> errors;
	std::map<uint64_t, std::unique_ptr<PendingUpdate>> pending_updates;
	std::set<ModelCacheId> unregistering;
	std::shared_ptr<const CacheSnapshot> published_snapshot;

	mutable std::mutex mutex;
	std::condition_variable work_available;
	std::thread worker;
};

} // namespace nx

#endif // NX_NEXUS_CACHE_H
