#include "spatial_sort.h"
#include <algorithm>
#include <iostream>
#include <assert.h>
#include <limits>
#include <stdexcept>
#include "../src/core/log.h"


namespace nx {

// Expand a 21-bit integer into 63 bits by inserting 2 zeros after each bit
static uint64_t expand_bits_21(uint32_t v) {
	uint64_t x = v & 0x1fffff;  // Only keep 21 bits
	x = (x | x << 32) & 0x1f00000000ffffull;
	x = (x | x << 16) & 0x1f0000ff0000ffull;
	x = (x | x << 8)  & 0x100f00f00f00f00full;
	x = (x | x << 4)  & 0x10c30c30c30c30c3ull;
	x = (x | x << 2)  & 0x1249249249249249ull;
	return x;
}

uint64_t morton_code(float x, float y, float z) {
	//Assumes x, y 0 are in the interval[0, 1] and quantize to 21 bits
	uint32_t xx = static_cast<uint32_t>(x * 2097151.0f); // 2^21 - 1
	uint32_t yy = static_cast<uint32_t>(y * 2097151.0f);
	uint32_t zz = static_cast<uint32_t>(z * 2097151.0f);

	// Interleave 21 bits per axis into 63-bit Morton code
	uint64_t code = 0;
	code |= expand_bits_21(xx);
	code |= expand_bits_21(yy) << 1;
	code |= expand_bits_21(zz) << 2;

	return code;
}

// Pair of (morton_code, original_index)
struct MortonPair {
	uint64_t code;
	Index index;

	bool operator<(const MortonPair& other) const {
		return code < other.code;
	}
};

// Merge two sorted ranges
static void merge_ranges(
	std::vector<MortonPair>& pairs,
	size_t left, size_t mid, size_t right,
	std::vector<MortonPair>& temp) {

	size_t i = left;
	size_t j = mid;
	size_t k = 0;

	while (i < mid && j < right) {
		if (pairs[i] < pairs[j]) {
			temp[k++] = pairs[i++];
		} else {
			temp[k++] = pairs[j++];
		}
	}

	while (i < mid) temp[k++] = pairs[i++];
	while (j < right) temp[k++] = pairs[j++];

	// Copy back
	for (k = 0; k < right - left; ++k) {
		pairs[left + k] = temp[k];
	}
}

// Iterative merge sort
static void merge_sort(std::vector<MortonPair>& pairs) {
	size_t n = pairs.size();
	if (n <= 1) return;

	std::vector<MortonPair> temp(n);

	// Bottom-up merge sort
	for (size_t width = 1; width < n; width *= 2) {
		for (size_t left = 0; left < n; left += 2 * width) {
			size_t mid = std::min(left + width, n);
			size_t right = std::min(left + 2 * width, n);

			if (mid < right) {
				merge_ranges(pairs, left, mid, right, temp);
			}
		}
	}
}

std::vector<Index> spatial_sort_positions(MappedMesh& mesh) {
	Index num_positions = mesh.positions.size();
	nx::debug << "Spatial sorting " << num_positions << " positions..." << std::endl;

	if (num_positions == 0) {
		return std::vector<Index>();
	}
	const bool has_colors = !mesh.colors.empty();
	if (has_colors && mesh.colors.size() != num_positions)
		throw std::runtime_error("Spatial sort: color count does not match position count");

	Aabb &bounds = mesh.bounds;
	bounds.max = bounds.min = mesh.positions[0];
	for (Index i = 0; i < num_positions; ++i) {
		const Vector3f& p = mesh.positions[i];
		bounds.max.x = std::max(bounds.max.x, p.x);
		bounds.max.y = std::max(bounds.max.y, p.y);
		bounds.max.z = std::max(bounds.max.z, p.z);
		bounds.min.x = std::min(bounds.min.x, p.x);
		bounds.min.y = std::min(bounds.min.y, p.y);
		bounds.min.z = std::min(bounds.min.z, p.z);
	}

	// Normalize positions to [0, 1]
	float size_x = mesh.bounds.max.x - mesh.bounds.min.x;
	float size_y = mesh.bounds.max.y - mesh.bounds.min.y;
	float size_z = mesh.bounds.max.z - mesh.bounds.min.z;
	float max_dim = std::max({size_x, size_y, size_z});

	// Compute Morton codes for all positions
	std::vector<MortonPair> pairs;
	pairs.reserve(num_positions);

	for (Index i = 0; i < num_positions; ++i) {
		const Vector3f& p = mesh.positions[i];

		// Normalize to [0, 1]
		float nx = (p.x - mesh.bounds.min.x) / max_dim;
		float ny = (p.y - mesh.bounds.min.y) / max_dim;
		float nz = (p.z - mesh.bounds.min.z) / max_dim;

		MortonPair pair;
		pair.code = morton_code(nx, ny, nz);
		pair.index = i;
		pairs.push_back(pair);
	}

	merge_sort(pairs);

	// Build remapping array: remap[old_index] = new_index
	std::vector<Index> remap(num_positions);

	// Deduplicate vertices that map to the same Morton code.
	// If two vertices have the same code, consider them identical only
	// if their Euclidean distance is within `eps`.
	std::vector<Vector3f> unique_positions;
	unique_positions.reserve(num_positions);
	std::vector<Rgba8> unique_colors;
	if (has_colors)
		unique_colors.reserve(num_positions);

	// eps relative to spatial extent
	float eps = std::max(1e-9f, max_dim * 1e-6f);
	float eps2 = eps * eps;

	Index unique_count = 0;
	for (Index sorted_idx = 0; sorted_idx < num_positions; ++sorted_idx) {
		Index old_idx = pairs[sorted_idx].index;
		const Vector3f& p = mesh.positions[old_idx];

		bool merged = false;
		// If the Morton code is equal to previous entries, search backwards
		// through the sorted list while the code remains equal and try to
		// match against any previously created unique position.
		if (sorted_idx > 0 && pairs[sorted_idx].code == pairs[sorted_idx - 1].code) {
			uint64_t code = pairs[sorted_idx].code;
			size_t k = sorted_idx;
			while (k > 0) {
				--k;
				if (pairs[k].code != code)
					break;
				Index earlier_old = pairs[k].index;
				Index mapped = remap[earlier_old];
				
				const Vector3f& cand = unique_positions[mapped];
				const bool same_color = !has_colors ||
					(mesh.colors[old_idx].r == unique_colors[mapped].r &&
					 mesh.colors[old_idx].g == unique_colors[mapped].g &&
					 mesh.colors[old_idx].b == unique_colors[mapped].b &&
					 mesh.colors[old_idx].a == unique_colors[mapped].a);
				if(cand == p && same_color) {
					remap[old_idx] = mapped;
					merged = true;
					break;
				}
			}
		}

		if (!merged) {
			unique_positions.push_back(p);
			if (has_colors)
				unique_colors.push_back(mesh.colors[old_idx]);
			remap[old_idx] = unique_count;
			++unique_count;
		}
	}

	// Write unique positions back (shrink to unique_count)
	nx::debug << "Writing sorted (deduplicated) positions... (" << unique_count << " -> " << num_positions << ")" << std::endl;
	mesh.positions.resize(unique_count);
	for (Index i = 0; i < unique_count; ++i) {
		mesh.positions[i] = unique_positions[i];
	}
	if (has_colors) {
		mesh.colors.resize(unique_count);
		std::copy(unique_colors.begin(), unique_colors.end(), mesh.colors.data());
	}

	nx::debug << "Spatial sort complete." << std::endl;
	return remap;
}

void remap_wedge_positions(MappedMesh& mesh, const std::vector<Index>& remap) {
	if (remap.empty()) return;

	nx::debug << "Remapping wedge positions..." << std::endl;

	Index num_wedges = mesh.wedges.size();
	for (Index i = 0; i < num_wedges; ++i) {
		Wedge& w = mesh.wedges[i];
		if (w.p < remap.size()) {
			w.p = remap[w.p];
		}
	}

	nx::debug << "Remapping complete." << std::endl;
}

std::vector<Index> sort_wedges_by_position(MappedMesh& mesh) {
	Index num_wedges = mesh.wedges.size();
	nx::debug << "Sorting " << num_wedges << " wedges by position index..." << std::endl;

	if (num_wedges == 0) {
		return std::vector<Index>();
	}

	// Create index array for sorting
	std::vector<Index> indices(num_wedges);
	for (Index i = 0; i < num_wedges; ++i) {
		indices[i] = i;
	}

	// Sort indices by wedge position
	std::sort(indices.begin(), indices.end(), [&mesh](Index a, Index b) {
		return mesh.wedges[a].p < mesh.wedges[b].p;
	});

	// Build remapping array and sorted wedges
	std::vector<Index> remap(num_wedges);
	std::vector<Wedge> sorted_wedges(num_wedges);

	for (Index new_idx = 0; new_idx < num_wedges; ++new_idx) {
		Index old_idx = indices[new_idx];
		remap[old_idx] = new_idx;
		sorted_wedges[new_idx] = mesh.wedges[old_idx];
	}

	// Write sorted wedges back
	for (Index i = 0; i < num_wedges; ++i) {
		mesh.wedges[i] = sorted_wedges[i];
	}

	nx::debug << "Wedge sorting complete." << std::endl;
	return remap;
}

static std::vector<Index> unify_wedges_by_position_and_attributes(
	MappedMesh& mesh) {
	Index num_wedges = mesh.wedges.size();

	nx::debug << "Unifying wedges by position/attributes..." << std::endl;

	std::vector<Index> remap(num_wedges);
	std::vector<Wedge> unified;
	unified.reserve(num_wedges);

	Index start = 0;
	while (start < num_wedges) {
		Index p = mesh.wedges[start].p;
		Index end = start + 1;
		while (end < num_wedges && mesh.wedges[end].p == p) {
			++end;
		}

		Index group_base = static_cast<Index>(unified.size());
		for (Index i = start; i < end; ++i) {
			const Wedge& w = mesh.wedges[i];
			bool merged = false;

			for (Index j = group_base; j < unified.size(); ++j) {
				const Wedge& u = unified[j];
				if (w.n == u.n && w.t == u.t) {
					remap[i] = j;
					merged = true;
					break;
				}
			}

			if (!merged) {
				remap[i] = static_cast<Index>(unified.size());
				unified.push_back(w);
			}
		}

		start = end;
	}

	mesh.wedges.resize(unified.size());
	for(size_t i = 0; i < unified.size(); i++)
		mesh.wedges[i] = unified[i];

	nx::debug << "Wedge unification complete: " << num_wedges << " -> " << mesh.wedges.size() << std::endl;
	return remap;
}

void remap_triangle_wedges(MappedMesh& mesh, const std::vector<Index>& remap) {
	nx::debug << "Remapping triangle wedge indices..." << std::endl;

	Index num_triangles = mesh.triangles.size();
	for (Index i = 0; i < num_triangles; ++i) {
		Triangle& tri = mesh.triangles[i];
		for (int j = 0; j < 3; ++j) {
				tri.w[j] = remap[tri.w[j]];
		}
	}
}

void sort_normals_by_wedge(MappedMesh& mesh) {
	if(!mesh.has_normals || mesh.normals.size() == 0)
		return;

	Index num_wedges = mesh.wedges.size();
	Index num_normals = mesh.normals.size();

	std::vector<Index> remap(num_normals, NONE);
	std::vector<Vector3f> sorted;
	sorted.reserve(num_normals);

	for (Index i = 0; i < num_wedges; ++i) {
		Wedge& w = mesh.wedges[i];
		Index nidx = w.n;
		assert(w.n != NONE);
		
		Index& mapped = remap[nidx];
		if (mapped == NONE) {
			mapped = static_cast<Index>(sorted.size());
			sorted.push_back(mesh.normals[nidx]);
		}
		w.n = mapped;
	}

	mesh.normals.resize(sorted.size());
	for (Index i = 0; i < sorted.size(); ++i) {
		mesh.normals[i] = sorted[i];
	}
}
void sort_textures_by_wedge(MappedMesh& mesh) {
	if(!mesh.has_textures || mesh.texcoords.size())
		return;

	Index num_wedges = mesh.wedges.size();
	Index num_textures = mesh.texcoords.size();


	std::vector<Index> remap(num_textures, NONE);
	std::vector<Vector2f> sorted;
	sorted.reserve(num_textures);

	for (Index i = 0; i < num_wedges; ++i) {
		Wedge& w = mesh.wedges[i];
		Index tidx = w.t;
		if (tidx >= num_textures) {
			w.t = 0;
			continue;
		}
		Index& mapped = remap[tidx];
		if (mapped == NONE) {
			mapped = static_cast<Index>(sorted.size());
			sorted.push_back(mesh.texcoords[tidx]);
		}
		w.t = mapped;
	}

	mesh.texcoords.resize(sorted.size());
	for (Index i = 0; i < sorted.size(); ++i) {
		mesh.texcoords[i] = sorted[i];
	}
}

void sort_triangles_by_wedge(MappedMesh& mesh) {
	Index num_triangles = mesh.triangles.size();
	nx::debug << "Sorting " << num_triangles << " triangles by smallest wedge index..." << std::endl;

	// Create index array for sorting
	std::vector<Index> indices(num_triangles);
	for (Index i = 0; i < num_triangles; ++i) {
		indices[i] = i;
	}

	// Sort indices by minimum wedge index in triangle
	std::sort(indices.begin(), indices.end(), [&mesh](Index a, Index b) {
		const Triangle& ta = mesh.triangles[a];
		const Triangle& tb = mesh.triangles[b];
		Index min_a = std::min({ta.w[0], ta.w[1], ta.w[2]});
		Index min_b = std::min({tb.w[0], tb.w[1], tb.w[2]});
		return min_a < min_b;
	});

	// Build sorted triangles
	std::vector<Triangle> sorted_triangles(num_triangles);
	for (Index new_idx = 0; new_idx < num_triangles; ++new_idx) {
		Index old_idx = indices[new_idx];
		sorted_triangles[new_idx] = mesh.triangles[old_idx];
	}

	// Write sorted triangles back
	for (Index i = 0; i < num_triangles; ++i) {
		mesh.triangles[i] = sorted_triangles[i];
	}

	// Also remap material_ids if present
	if (mesh.material_ids.size() == num_triangles) {
		std::vector<Index> sorted_materials(num_triangles);
		for (Index new_idx = 0; new_idx < num_triangles; ++new_idx) {
			Index old_idx = indices[new_idx];
			sorted_materials[new_idx] = mesh.material_ids[old_idx];
		}
		for (Index i = 0; i < num_triangles; ++i) {
			mesh.material_ids[i] = sorted_materials[i];
		}
	}

	nx::debug << "Triangle sorting complete." << std::endl;
}

void spatial_sort_mesh(MappedMesh& mesh) {
	// Sort the vertices spatially and reindex
	std::vector<Index> position_remap = spatial_sort_positions(mesh);
	remap_wedge_positions(mesh, position_remap);
	
	// Sort wedges by position index and reindex triangles
	std::vector<Index> wedge_sort_remap = sort_wedges_by_position(mesh);

	sort_normals_by_wedge(mesh);
	sort_textures_by_wedge(mesh);
	
	remap_triangle_wedges(mesh, wedge_sort_remap);

	std::vector<Index> wedge_unify_remap = unify_wedges_by_position_and_attributes(mesh);
	remap_triangle_wedges(mesh, wedge_unify_remap);

	// Sort triangles by smallest wedge index
	sort_triangles_by_wedge(mesh);
}

} // namespace nx
