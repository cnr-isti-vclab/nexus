#pragma once

#include <cstdint>

#include "../nxsbuild/merge_simplify_split.h"
#include "../../src/core/material.h"

namespace nx {

class TextureCache;

struct ParametrizationOptions {
	uint32_t padding = 2;
	float texels_per_unit = 1.0f;
	uint32_t resolution = 1024;
	bool use_bruteforce = true;
	bool block_align = false; //set true for compressed textures, false for better packing
	bool rotate_charts = true;
	bool rotate_charts_to_axis = true;
	float max_chart_area = 0.0f;
	float max_boundary_length = 0.0f;
	float normal_deviation_weight = 2.0f;
	float roundness_weight = 0.01f;
	float straightness_weight = 6.0f;
	float normal_seam_weight = 4.0f;
	float texture_seam_weight = 0.5f;
	float max_cost = 4.0f;
	uint32_t max_iterations = 1;
};

struct ParametrizationMetrics {
	double normalized_rms_stretch = 0.0; // 1 is isometric; higher values indicate more distortion.
	uint32_t chart_count = 0;
	double texture_occupancy = 0.0;
};

// Generates a new UV parametrization for a merged mesh using xatlas.
// If metrics is provided, it receives the chart quality, chart count, and texture occupancy.
// Returns true on success, false on failure (mesh is left with best-effort UVs).
bool create_parametrization(NodeMesh& mesh,
	const ParametrizationOptions& options = {},
	ParametrizationMetrics* metrics = nullptr);

void rasterize_initial(TextureCache& texture_cache, const std::vector<Material>& materials, NodeMesh &source, NodeMesh &destination, int tex_res);
void reparametrize_initial_clusters(MappedMesh& mesh, std::vector<Material> &materials);
void reparametrize_initial_macronodes(MappedMesh& mesh, std::vector<Material> &materials);
void reparametrize_clusters(MappedMesh& mesh,
	MappedMesh& next_mesh,
	const std::vector<Material::TextureSlot>& active_slots,
	const std::vector<Material>& materials,
	bool halve_tex_res,
	int hierarchy_level);
void reparametrize_macronodes(MappedMesh& mesh,
	MappedMesh& next_mesh,
	const std::vector<Material::TextureSlot>& active_slots,
	const std::vector<Material>& materials,
	bool halve_tex_res,
	int hierarchy_level);

} // namespace nx
