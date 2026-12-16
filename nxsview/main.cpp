#include <iostream>
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileDialog>
#include <QSurfaceFormat>

#include "nxsview.h"

int main(int argc, char *argv[]) {
	QSurfaceFormat openGLFormat;
	openGLFormat.setRenderableType(QSurfaceFormat::OpenGL);
	openGLFormat.setVersion(4, 3);
	openGLFormat.setProfile(QSurfaceFormat::CoreProfile);
	openGLFormat.setDepthBufferSize(24);
	openGLFormat.setAlphaBufferSize(8);
	QSurfaceFormat::setDefaultFormat(openGLFormat);

	QApplication app(argc, argv);

	QCommandLineParser opt;
	opt.setApplicationDescription("ARGS specify a nexus file (specify more to join several nexus)");
	opt.addHelpOption();
	opt.addPositionalArgument("files", "nexus files", "[files...]");

	auto addValue = [&opt](const char *name, const char *shortName,
	                       const char *description, const char *defaultValue) {
		opt.addOption(QCommandLineOption({shortName, name}, description, name, defaultValue));
	};
	addValue("draw", "d", "max number of triangles (millions)", "3");
	addValue("error", "e", "target error in pixels", "1");
	addValue("ram", "m", "max ram used (in Mb)", "500");
	addValue("video", "g", "max video ram used (in Mb)", "250");
	addValue("cache", "c", "max number of items in cache", "100000");
	addValue("fov", "v", "field of view in degrees", "30");
	addValue("height", "H", "height of the window", "600");
	addValue("width", "w", "width of the window", "800");
	addValue("instances", "i", "number of instances", "1");
	addValue("prefetch", "p", "amount of node prefetching in prioritizer", "100");
	addValue("renderer", "r", "renderer backend (opengl, qrhi, or nexus)", "opengl");
	opt.addOption(QCommandLineOption({"S", "dontshare"}, "do not use another thread for textures"));
	opt.addOption(QCommandLineOption({"a", "autopositioning"}, "distribute models in a grid"));
	opt.process(app);

	const QString rendererName = opt.value("renderer").toLower();
	if(rendererName != "opengl" && rendererName != "nexus" &&
	   rendererName != "qrhi") {
		std::cerr << "Unknown renderer: " << qPrintable(rendererName)
		          << " (choose opengl, nexus, or qrhi)\n";
		return -1;
	}
	const bool useQrhi = rendererName == "qrhi";
	const bool useNexus = rendererName == "nexus";

	const double draw = opt.value("draw").toDouble();
	const double targetError = opt.value("error").toDouble();
	const double ramCapacity = opt.value("ram").toDouble();
	const double gpuCapacity = opt.value("video").toDouble();
	const double cache = opt.value("cache").toDouble();
	const int fov = opt.value("fov").toInt();
	const int width = opt.value("width").toInt();
	const int height = opt.value("height").toInt();
	const int instances = opt.value("instances").toInt();

	QStringList inputs = opt.positionalArguments();
	if(inputs.isEmpty()) {
		inputs = QFileDialog::getOpenFileNames(
			nullptr, "Import Nxs/Nxz", QDir::homePath(),
			"All known files (*.nxs *.nxz);;nxs file (*.nxs);;nxz file (*.nxz)");
		if(inputs.isEmpty()) {
			std::cerr << "No input files specified.\n"
			          << qPrintable(opt.helpText()) << '\n';
			return -1;
		}
	}

	const Nxsview::Backend backend = useQrhi ? Nxsview::Backend::QRhi
		: useNexus ? Nxsview::Backend::Nexus
		: Nxsview::Backend::OpenGL;
	Nxsview window(backend, !opt.isSet("dontshare"));
	window.scene.autopositioning = opt.isSet("autopositioning");
	window.scene.load(inputs, instances, useNexus, useNexus);
	window.setGeometry(100, 100, width, height);

	if(targetError < 0) {
		std::cerr << "Invalid error: " << targetError << '\n';
		return -1;
	}
	if(ramCapacity < 10) {
		std::cerr << "Ram parameter too low: " << ramCapacity << '\n';
		return -1;
	}
	if(gpuCapacity < 10) {
		std::cerr << "Extr parameter too low: " << gpuCapacity << '\n';
		return -1;
	}
	if(draw < 0.5) {
		std::cerr << "Draw parameter too low: " << draw << '\n';
		return -1;
	}
	if(cache < 10000) {
		std::cerr << "Disk parameter too low: " << cache << '\n';
		return -1;
	}

	nx::Controller &controller = window.scene.controller;
	controller.setOpenGLBackend(!useQrhi);
	if(!useNexus)
		controller.start();

	window.setPrimitives(draw);
	window.setError(targetError);
	window.setRam(ramCapacity);
	window.setGpu(gpuCapacity);
	window.setFov(fov);

	window.show();
	try {
		app.exec();
	} catch(const QString &error) {
		std::cout << "Fatal error: " << qPrintable(error) << '\n';
	}
	return 0;
}
