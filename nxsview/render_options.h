#ifndef NX_RENDER_OPTIONS_H
#define NX_RENDER_OPTIONS_H

#include "../src/core/signature.h"

#include <cstdint>

namespace nx {

struct RenderOptions {
	bool draw_normals = false;
	bool draw_colors = false;
	bool draw_triangles = true;
	bool draw_textures = false;
	bool draw_texcoords = false;
};

class RenderSettings {
public:
	enum Mode {
		TRIANGLES = 0x1,
		NORMALS = 0x2,
		COLORS = 0x4,
		TEXTURES = 0x8,
		PATCHES = 0x10,
		SPHERES = 0x20
	};

	uint32_t mode = TRIANGLES | NORMALS | COLORS | TEXTURES;
	bool frustum_culling = true;
	bool extracting = true;
	float fov = 60.0f;
	bool info = false;
	float target_error = 1.0f;
	uint32_t max_rendered = 0;
	uint64_t ram_capacity_bytes = 512ull * 1000 * 1000;
	uint64_t gpu_capacity_bytes = 256ull * 1000 * 1000;

	void setMode(Mode value, bool on) {
		if(on)
			mode |= value;
		else
			mode &= ~static_cast<uint32_t>(value);
	}
	void setFrustumCulling(bool on) { frustum_culling = on; }
	void setError(float error) { target_error = error; }
	void setMaxPrimitives(uint32_t count) { max_rendered = count; }
	void setRamCapacity(uint64_t bytes) { ram_capacity_bytes = bytes; }
	void setGpuCapacity(uint64_t bytes) { gpu_capacity_bytes = bytes; }

    RenderOptions optionsFor(const Signature &signature) const {
		return {
			signature.vertex.hasNormals() && (mode & NORMALS),
			signature.vertex.hasColors() && (mode & COLORS) && !(mode & PATCHES),
			signature.face.hasIndex() && (mode & TRIANGLES),
			signature.vertex.hasTextures() && (mode & TEXTURES),
			signature.vertex.hasTextures()
		};
	}
};

} // namespace nx

#endif // NX_RENDER_OPTIONS_H
