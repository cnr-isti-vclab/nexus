/*
Nexus

Copyright(C) 2012 - Federico Ponchio
ISTI - Italian National Research Council - Visual Computing Lab

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License (http://www.gnu.org/licenses/gpl.txt)
for more details.
*/
#include "scene.h"
#include "renderers/opengl/gl_nexus.h"

Scene::~Scene() {
	for(nx::GLNexus *model : models)
		delete model;
}

bool Scene::load(QStringList inputs, int instances, bool loadWithoutController,
                 bool loadNexusModels) {
	for(int i = 0; i < inputs.size(); i++) {
		if(loadNexusModels) {
			auto model = std::make_shared<nx::Nexus3D>();
			try {
				if(!model->open(inputs[i].toLatin1())) {
					std::cerr << "Could not load file: " << qPrintable(inputs[i]) << std::endl;
					return false;
				}
			} catch(const char *error) {
				std::cerr << "Could not load file: " << qPrintable(inputs[i])
				          << ": " << error << std::endl;
				return false;
			} catch(const std::exception &error) {
				std::cerr << "Could not load file: " << qPrintable(inputs[i])
				          << ": " << error.what() << std::endl;
				return false;
			}
			nexusModels.push_back(std::move(model));
			continue;
		}

		nx::GLNexus *nexus = new nx::GLNexus(loadWithoutController ? nullptr : &controller);

		try {
			if(!nexus->open(inputs[i].toLatin1())) {
				std::cerr << "Could not load file: " << qPrintable(inputs[i]) << std::endl;
				delete nexus;
				return false;
			}
		} catch(const char *error) {
			std::cerr << "Could not load file: " << qPrintable(inputs[i])
					  << ": " << error << std::endl;
			delete nexus;
			return false;
		}
		models.push_back(nexus);
	}

	//build scene
	const int n_nexus = static_cast<int>(
		loadNexusModels ? nexusModels.size() : models.size());
	int n_nodes = instances;
	if(n_nodes < n_nexus) n_nodes = n_nexus;
	//int side = (int)sqrt(n_nodes);


	for(int i = 0; i < n_nodes; i++) {
		Scene::Node node = loadNexusModels
			? Scene::Node(nexusModels[i % n_nexus])
			: Scene::Node(models[i % n_nexus]);
		nodes.push_back(node);
	}
	return true;
}

void Scene::update() {
	int n_nodes = nodes.size();

	if(autopositioning) {
		int side = (int)sqrt((double)n_nodes);
		for(unsigned int i = 0; i < nodes.size(); i++) {
			Scene::Node &node = nodes[i];
			if(node.inited) continue;

			nx::NexusData *nexus = node.data();
			if(nexus && nexus->loaded) {
				const int y  = i/side;
				const int x  = i - (y*side);

				//scale everything to 1
				const auto &bs = nexus->boundingSphere();
				float r = bs.Radius()*2;
				nx::Vector3f t{bs.Center()[0], bs.Center()[1], bs.Center()[2]};

				node.inited = true;
				node.transform = nx::Matrix4f::translation({(float)x, 0, (float)y});
				node.transform *= nx::Matrix4f::scale(1/r);
				node.transform *= nx::Matrix4f::translation(-t);
			}
		}
	} else {
		nx::Sphere sphere;
		for(unsigned int i = 0; i < nodes.size(); i++) {
			nx::NexusData *nexus = nodes[i].data();
			if(nexus && nexus->loaded) {
				const auto &bs = nexus->boundingSphere();
				sphere.add({{bs.Center()[0], bs.Center()[1], bs.Center()[2]}, bs.Radius()});
			}
		}

		float r = sphere.radius*2;
		for(unsigned int i = 0; i < nodes.size(); i++) {
			Scene::Node &node = nodes[i];
			node.transform = nx::Matrix4f::scale(1/r);
			node.transform *= nx::Matrix4f::translation(-sphere.center);
		}
	}
}
