#include "gl4_renderer.h"

#include <algorithm>
#include <exception>
#include <limits>

#include <QDebug>

#include "gl_nexus.h"

using namespace nx;

GL4Renderer::MacronodeResidency &GL4Renderer::residencyFor(GLNexus *nexus,
                                                          uint32_t node) {
	ModelResidency &nodes = residency[nexus];
	if(nodes.empty())
		nodes.resize(nexus->header.n_nodes);
	return nodes.at(node);
}

void GL4Renderer::dropGpu(GLNexus *nexus, uint32_t node,
                          MacronodeResidency &nodeResidency) {
	if(!nodeResidency.gpu)
		return;

	const uint64_t bytes = nexus->dropGpu(node);
	usedGpuBytes = bytes > usedGpuBytes ? 0 : usedGpuBytes - bytes;
	nodeResidency.gpu = false;
}

void GL4Renderer::dropRam(GLNexus *nexus, uint32_t node,
                          MacronodeResidency &nodeResidency) {
	if(!nodeResidency.ram)
		return;

	const uint64_t bytes = nexus->dropRam(node);
	usedRamBytes = bytes > usedRamBytes ? 0 : usedRamBytes - bytes;
	nodeResidency.ram = false;
}

bool GL4Renderer::evictOneGpu(GLNexus *exceptNexus, uint32_t exceptNode) {
	GLNexus *candidateNexus = nullptr;
	uint32_t candidateNode = 0;
	uint64_t oldestFrame = std::numeric_limits<uint64_t>::max();
	float lowestScreenError = std::numeric_limits<float>::max();

	// Prefer the lowest-error node; protect current-frame nodes and the active upload.
	for(auto &[model, nodes] : residency) {
		for(uint32_t node = 0; node < nodes.size(); ++node) {
			const MacronodeResidency &entry = nodes[node];
			if(!entry.gpu || entry.lastUsedFrame == frame ||
			   (model == exceptNexus && node == exceptNode))
				continue;
			if(entry.screenError < lowestScreenError ||
			   (entry.screenError == lowestScreenError &&
			    entry.lastUsedFrame < oldestFrame)) {
				lowestScreenError = entry.screenError;
				oldestFrame = entry.lastUsedFrame;
				candidateNexus = model;
				candidateNode = node;
			}
		}
	}

	if(!candidateNexus)
		return false;
	dropGpu(candidateNexus, candidateNode,
	        residency.at(candidateNexus).at(candidateNode));
	return true;
}

bool GL4Renderer::evictOneRam(GLNexus *exceptNexus, uint32_t exceptNode) {
	GLNexus *candidateNexus = nullptr;
	uint32_t candidateNode = 0;
	uint64_t oldestFrame = std::numeric_limits<uint64_t>::max();
	float lowestScreenError = std::numeric_limits<float>::max();

	for(auto &[model, nodes] : residency) {
		for(uint32_t node = 0; node < nodes.size(); ++node) {
			const MacronodeResidency &entry = nodes[node];
			if(!entry.ram || entry.lastUsedFrame == frame ||
			   (model == exceptNexus && node == exceptNode))
				continue;
			if(entry.screenError < lowestScreenError ||
			   (entry.screenError == lowestScreenError &&
			    entry.lastUsedFrame < oldestFrame)) {
				lowestScreenError = entry.screenError;
				oldestFrame = entry.lastUsedFrame;
				candidateNexus = model;
				candidateNode = node;
			}
		}
	}

	if(!candidateNexus)
		return false;

	MacronodeResidency &entry =
		residency.at(candidateNexus).at(candidateNode);
	dropGpu(candidateNexus, candidateNode, entry);
	dropRam(candidateNexus, candidateNode, entry);
	return true;
}

bool GL4Renderer::ensureResident(GLNexus *nexus, uint32_t node) {
	MacronodeResidency &entry = residencyFor(nexus, node);
	if(entry.gpu)
		return true;

	if(!entry.ram) {
		uint64_t bytes = 0;
		try {
			bytes = nexus->loadRam(node);
		} catch(const char *error) {
			qWarning() << "GL4 renderer failed loading macronode" << node
			           << "from" << QString::fromStdString(nexus->url) << ":" << error;
			return false;
		} catch(const std::exception &error) {
			qWarning() << "GL4 renderer failed loading macronode" << node
			           << "from" << QString::fromStdString(nexus->url) << ":"
			           << error.what();
			return false;
		}

		if(!nexus->nodedata[node].memory) {
			qWarning() << "GL4 renderer loader returned without macronode data"
			           << node << "from" << QString::fromStdString(nexus->url);
			return false;
		}

		entry.ram = true;
		usedRamBytes += bytes;
		while(usedRamBytes > ramCapacity && evictOneRam(nexus, node)) {}
		if(usedRamBytes > ramCapacity) {
			dropRam(nexus, node, entry);
			qWarning() << "GL4 renderer RAM capacity cannot hold macronode" << node;
			return false;
		}
	}

	uint64_t bytes = 0;
	try {
		bytes = nexus->loadGpu(node);
	} catch(const std::exception &error) {
		qWarning() << "GL4 renderer failed uploading macronode" << node
		           << "from" << QString::fromStdString(nexus->url) << ":"
		           << error.what();
		return false;
	}

	if(!nexus->nodedata[node].vbo) {
		qWarning() << "GL4 renderer upload did not create a vertex buffer for macronode"
		           << node << "from" << QString::fromStdString(nexus->url);
		return false;
	}

	entry.gpu = true;
	usedGpuBytes += bytes;
	while(usedGpuBytes > gpuCapacity && evictOneGpu(nexus, node)) {}
	if(usedGpuBytes > gpuCapacity) {
		dropGpu(nexus, node, entry);
		qWarning() << "GL4 renderer GPU capacity cannot hold macronode" << node;
		return false;
	}
	return true;
}

Traversal::Action GL4Renderer::expand(HeapNode h) {
	if(h.node > last_node)
		last_node = h.node;

	auto *nexus = static_cast<GLNexus *>(this->nexus);
	MacronodeResidency &entry = residencyFor(nexus, h.node);
	if(!entry.hasScreenError || entry.screenErrorFrame != frame) {
		entry.screenError = h.error;
		entry.screenErrorFrame = frame;
		entry.hasScreenError = true;
	} else {
		entry.screenError = std::max(entry.screenError, h.error);
	}

	if(h.node != 0 &&
	   (h.error < target_error ||
	    (max_rendered && stats.instance_rendered > max_rendered)))
		return BLOCK;

	if(!ensureResident(nexus, h.node))
		return BLOCK;

	Node &node = nexus->nodes[h.node];
	stats.instance_error = h.error;
	errors[h.node] = h.error;
	if(h.visible) {
		bool visible;
		const Sphere sphere = node.tightSphere();
		metric.getError(sphere, node.error, visible);
		if(visible)
			stats.instance_rendered += nexus->nodeVertexCount(h.node) / 2;
	}

	residencyFor(nexus, h.node).lastUsedFrame = frame;
	return EXPAND;
}

void GL4Renderer::releaseResources() {
	for(auto &[nexus, nodes] : residency) {
		for(uint32_t node = 0; node < nodes.size(); ++node) {
			MacronodeResidency &entry = nodes[node];
			dropGpu(nexus, node, entry);
			dropRam(nexus, node, entry);
		}
	}
	residency.clear();
	usedRamBytes = 0;
	usedGpuBytes = 0;
	GLRenderer::releaseResources();
}
