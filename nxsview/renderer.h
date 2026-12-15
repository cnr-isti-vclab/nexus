#ifndef NX_RENDERER_H
#define NX_RENDERER_H

#include <chrono>
#include <vector>

#include "../src/core/traversal.h"
#include "metric.h"
#include "render_options.h"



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

	uint32_t instance_rendered;   //number of primitives rendered in this instance
	float instance_error;         //max error in this instance

	std::chrono::steady_clock::time_point time{};
};


class Renderer: public Traversal {
public:
	using Mode = RenderSettings::Mode;
	using RenderOptions = nx::RenderOptions;

	Metric metric;
	//Instance *instance;

	Stats stats;

	Renderer():
		frame(0) {}

	void startFrame();
	virtual void getView() = 0;
	void getView(const float *proj, const float *modelview, const int *viewport);
	void nearFar(GLNexus *instance, float &near_distance, float &far_distance);
	void render(GLNexus *instance, const RenderSettings &settings,
	            bool getview = true, int wait = 0);
	virtual void endFrame();

	void resetStats() { stats.resetAll(); }

protected:
	virtual void setCurrentController(Controller *) {}
	//    uint32_t current_rendered;

	uint32_t frame;                //enough for 4 years of 30fps.
	const RenderSettings *frameSettings = nullptr;

	uint32_t last_node; //max index of a node selected;
	std::vector<float> errors;

	Action expand(HeapNode h);
	float nodeError(uint32_t n, bool &visible);
	void verifyErrorSaturation(GLNexus *instance);

	virtual void beginRender(const RenderOptions &options) = 0;
	virtual void renderSelected(GLNexus *nexus, const RenderOptions &options,
	                            const RenderSettings &settings) = 0;
	virtual void endRender(const RenderOptions &options) = 0;

	std::vector<nx::Token *> locked; //to unlock at the end of the function
};



} //namespace

#endif // RENDERER_H
