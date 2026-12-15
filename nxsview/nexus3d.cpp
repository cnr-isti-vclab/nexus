#include "nexus3d.h"

#include <algorithm>
#include <stdexcept>

namespace nx {

Nexus3D::Nexus3D() = default;

Nexus3D::~Nexus3D() {
	flush();
}

void Nexus3D::initIndex() {
	NexusData::initIndex();
	status.assign(header.n_nodes, NodeStatus::Unloaded);
	error.assign(header.n_nodes, 0.0f);
}

void Nexus3D::flush() {
	NexusData::flush();
	loaded = false;
	status.clear();
	error.clear();
}

void Nexus3D::resetErrors() {
	std::fill(error.begin(), error.end(), 0.0f);
}

void Nexus3D::resetCacheState() {
	for(uint32_t node = 0; node + 1 < header.n_nodes; ++node) {
		NodeData &data = nodedata[node];
		if(data.vbo || data.fbo)
			throw std::logic_error("cannot reset Nexus3D while legacy GPU buffers are active");
		if(data.memory)
			dropRam(node);
		status[node] = NodeStatus::Unloaded;
	}
	resetErrors();
}

void Nexus3D::setError(uint32_t node, float priority) {
	if(node >= error.size())
		throw std::out_of_range("Nexus3D node priority index is out of range");
	error[node] = std::max(error[node], priority);
}

float Nexus3D::nodeError(uint32_t node) const {
	if(node >= error.size())
		throw std::out_of_range("Nexus3D node priority index is out of range");
	return error[node];
}

} // namespace nx
