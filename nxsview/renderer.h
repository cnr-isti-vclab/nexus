#ifndef NX_RENDERER_H
#define NX_RENDERER_H

#include <chrono>
#include <vector>

#include "../src/core/traversal.h"
#include "metric.h"



namespace nx {


// Attribute index.
enum {
	ATTRIB_VERTEX = 0,
	ATTRIB_NORMAL = 1,
	ATTRIB_COLOR = 2,
	ATTRIB_TEXTCOORD = 3,
	NUM_ATTRIBUTES = 4
};

class GLNexus;
class Controller;
class Token;

class Stats {
public:
	Stats() { resetAll(); }
	void resetAll();
	void resetCurrent();

	uint32_t rendered;      //number of primitives rendered per frame.
	float error;            //max error globally
	float fps;

	uint32_t patch_rendered;
	uint32_t node_rendered;       //inside view frustum
	uint32_t frustum_culled;      //
	uint32_t cone_culled;         //patches pointing away from the viewer.
	uint32_t occlusion_culled;    //patches removed by oclcusion culling

	uint32_t instance_rendered;   //number of primitives rendered in this instance
	float instance_error;         //max error in this instance

	std::chrono::steady_clock::time_point time{};
};


class Renderer: public Traversal {
public:
	enum Mode { TRIANGLES = 0x1, NORMALS = 0x2, COLORS = 0x4, TEXTURES = 0x8, PATCHES = 0x10, SPHERES = 0x20 };

	Metric metric;
	uint32_t mode;
	//Instance *instance;
	bool cone_culling;
	bool frustum_culling;        //perform frustum culling on patches
	bool occlusion_culling;

	float target_error, target_fps;
	uint32_t max_rendered;//unused at the moment

	Stats stats;

	Renderer():
		mode(TRIANGLES | NORMALS | COLORS | TEXTURES),
		cone_culling(false), frustum_culling(true), occlusion_culling(false),
		target_error(1.0f), max_rendered(0), frame(0) {}

	void startFrame();
	virtual void getView() = 0;
	void getView(const float *proj, const float *modelview, const int *viewport);
	void nearFar(GLNexus *instance, float &near_distance, float &far_distance);
	void render(GLNexus *instance, bool getview = true, int wait = 0);
	virtual void endFrame();

	void setMode(Mode mode, bool on);
	void setConeCulling(bool on) { cone_culling = on; }
	void setFrustumCulling(bool on) { frustum_culling = on; }
	void setOcclusionCulling(bool on) { occlusion_culling = on; }

	void setFps(float fps) { target_fps = fps; }
	void setError(float error) { target_error = error; }
	void setMaxPrimitives(uint32_t t) { max_rendered = t; }
	virtual void setRamCapacity(uint64_t) {}
	virtual void setGpuCapacity(uint64_t) {}
	void resetStats() { stats.resetAll(); }

protected:
	virtual void setCurrentController(Controller *) {}
	//    uint32_t current_rendered;

	uint32_t frame;                //enough for 4 years of 30fps.

	uint32_t last_node; //max index of a node selected;
	std::vector<float> errors;

	Action expand(HeapNode h);
	float nodeError(uint32_t n, bool &visible);
	void verifyErrorSaturation(GLNexus *instance);

	struct RenderOptions {
		bool draw_normals;
		bool draw_colors;
		bool draw_triangles;
		bool draw_textures;
		bool draw_texcoords;
	};

	virtual void beginRender(const RenderOptions &options) = 0;
	virtual void renderSelected(GLNexus *nexus, const RenderOptions &options) = 0;
	virtual void endRender(const RenderOptions &options) = 0;

	std::vector<nx::Token *> locked; //to unlock at the end of the function
};



} //namespace

#endif // RENDERER_H
