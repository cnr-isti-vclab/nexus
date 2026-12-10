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
#include "controller.h"

#ifdef NXSVIEW_DEBUG_NODE_LOADING
#include <QDebug>
#endif

using namespace nx;

//TODO how to auto-guess ram and gpu?
Controller::Controller(): max_tokens(300), max_ram(512*1000*1000), max_gpu(256*1000*1000) {
	ram_cache.setCapacity(max_ram);
	ram_cache.setTransferThreads(4);
	gpu_cache.setCapacity(max_gpu);

	addCache(&ram_cache);
	addCache(&gpu_cache);
	//setMaxTokens(max_tokens);
}

void Controller::setWidget(QOpenGLWidget *widget) {
	//TODO check destruction of widget
#if defined(SHARED_CONTEXT)
	gpu_cache.shared = widget;
#endif
}

void Controller::load(GLNexus *nexus) {
	ram_cache.add(nexus);
	ram_cache.input->check_queue.open();
}

bool Controller::addToken(Token *token) {
	if(!vcg::Controller<Token>::addToken(token))
		return false;

#ifdef NXSVIEW_DEBUG_NODE_LOADING
	qInfo() << "Scheduled node load" << token->node
	        << "from" << QString::fromStdString(token->nexus->url);
#endif
	return true;
}

void Controller::flush(GLNexus *nexus) {
	{
		std::lock_guard<std::mutex> locker(ram_cache.loading_mutex);
		ram_cache.loading.remove(nexus);
	}
	TokenRemover remover(nexus);
	if(!stopped) {
		removeTokens(remover);
		return;
	}
	for(int i = static_cast<int>(caches.size()) - 1; i >= 0; --i)
		caches[i]->flush(remover);
	provider.flush(remover);
}

bool Controller::hasCacheChanged() {
	return newData();
}

void Controller::endFrame() {
#if !defined(SHARED_CONTEXT)
	gpu_cache.dropGpu();
#endif
	updatePriorities();
}
