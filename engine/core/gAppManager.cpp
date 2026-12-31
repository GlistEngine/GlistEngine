/*
 * gAppManager.cpp
 *
 *  Created on: May 6, 2020
 *      Author: Noyan Culum
 */

#include "gAppManager.h"
#include "gInputManager.h"
#include "gBaseComponent.h"
#include "gBasePlugin.h"
#include "gEventHook.h"
#include "gBaseApp.h"
#include "gCanvasManager.h"
#include "gGUIFrame.h"
#include "gVKRenderEngine.h"

#include <algorithm>
#include <thread>
#include "gGUIAppThread.h"
#include "gTracy.h"

// Platform specific window implementation
#if defined(WIN32) || defined(LINUX) || TARGET_OS_OSX
#include "gGLFWWindow.h"
#elif defined(ANDROID)
#include "gAndroidWindow.h"
#include "gAndroidCanvas.h"
#include "gAndroidApp.h"
#include "gAndroidUtil.h"
#elif TARGET_OS_IPHONE || TARGET_OS_SIMULATOR
#   include "gIOSWindow.h"
#   include "gIOSCanvas.h"
#   include "gIOSApp.h"
#   include "gIOSMain.h"
#elif defined(EMSCRIPTEN)
#include "gGLFWWindow.h"
#include "gWebCanvas.h"
#include "gWebApp.h"
#include "emscripten.h"
#endif

void gStartEngine(gBaseApp* baseApp, const std::string& appName, int windowMode, int width, int height, bool isResizable, int renderEngine) {
    gStartEngine(baseApp, appName, windowMode, width, height, G_SCREENSCALING_AUTO_ONCE, width, height, isResizable, renderEngine);
}

void gStartEngine(gBaseApp* baseApp, const std::string& appName, int windowMode, int unitWidth, int unitHeight, int screenScaling, int width, int height, bool isResizable, int renderEngine) {
    if(windowMode == G_WINDOWMODE_NONE) windowMode = G_WINDOWMODE_APP;
#if TARGET_OS_IPHONE || TARGET_OS_SIMULATOR
    ios_main(baseApp, appName.c_str(), windowMode, unitWidth, unitHeight, screenScaling, width, height, isResizable, renderEngine);
#elif defined(ANDROID)
    gAppManager* manager = new gAppManager(appName, baseApp, width, height, windowMode, unitWidth, unitHeight, screenScaling, isResizable, G_LOOPMODE_NORMAL);
    manager->setRenderEngine(renderEngine);
#else
    gAppManager manager(appName, baseApp, width, height, windowMode, unitWidth, unitHeight, screenScaling, isResizable, G_LOOPMODE_NORMAL);
	manager.setRenderEngine(renderEngine);
	manager.runApp();
#endif
}

void gStartEngine(gBaseApp* baseApp, const std::string& appName, int loopMode) {
#if !(defined(GLIST_OPENGLES))
	gAppManager manager(appName, baseApp, 0, 0, G_WINDOWMODE_NONE, 0, 0, G_SCREENSCALING_NONE, false, loopMode);
	manager.runApp();
#else
	throw std::runtime_error("windowless applications are not supported yet for this platform!");
#endif
}

int pow(int x, int p) {
    int i = 1;
    for (int j = 1; j <= p; j++) i *= x;
    return i;
}

gAppManager* appmanager = nullptr;

#ifdef EMSCRIPTEN
void emscriptenTick() {
	appmanager->emscriptenLoop();
}
#endif

gAppManager::gAppManager(const std::string& appName, gBaseApp *baseApp, int width, int height,
                         int windowMode, int unitWidth, int unitHeight, int screenScaling,
                         bool isResizable, int loopMode) : appname(appName), app(baseApp), width(width), height(height),
                                                                 windowmode(windowMode), unitwidth(unitWidth), unitheight(unitHeight), screenscaling(screenScaling),
                                                                 isresizable(isResizable), loopmode(loopMode) {
	ansilocale = "";
#if defined(WIN32)
	ansilocale = setlocale(LC_ALL, ".ACP");
#endif
    appmanager = this;
	inputmanager = new gInputManager();
	if(windowMode != G_WINDOWMODE_NONE) {
		canvasmanager = new gCanvasManager();
	} else {
		canvasmanager = nullptr;
	}
	guimanager = nullptr;
    initialized = false;
    initializedbefore = false;
    iscanvasset = false;
    isrunning = false;
    setupcomplete = false;
    guiappthread = nullptr;
    // Mouse
    ismouseentered = false;
    mousebuttonstate = 0;
    for(int i = 0; i < maxmousebuttonnum; i++) {
        mousebuttonpressed[i] = false;
    }
    stepmode = STEPMODE_FRAME;
    targetframerate = 60;
	framerate = targetframerate;
    updateTime();
    starttime = AppClock::now();
    endtime = starttime;
    deltatime = AppClockDuration(0);
    totaltime = 0;
    totalupdates = 0;
    totaldraws = 0;
    isupdatethreadrunning = false;
    updatetargetrate = 60;
    updatetargettimestep = AppClockDuration(1'000'000'000 / (updatetargetrate + 1));
    updaterate = 0;
    totalupdatesforups = 0;
    updatetotaltime = 0;
    iswindowfocused = false;
#if GLIST_ANDROID || GLIST_IOS || GLIST_WEB
    deviceorientation = DEVICEORIENTATION_PORTRAIT;
    olddeviceorientation = DEVICEORIENTATION_PORTRAIT;
    delayedresize = false;
#endif

    // Joystick
    isjoystickenabled = false;
    for(int i = 0; i < maxjoysticknum; i++) {
        for(int j = 0; j < maxjoystickbuttonnum; j++) joystickbuttonstate[i][j] = false;
        joystickconnected[i] = false;
    }
    joystickaxecount = 0;
    eventhandler = G_BIND_FUNCTION(onEvent);

	if (appname.empty()) {
		appname = "GlistApp";
	}
	if(windowMode != G_WINDOWMODE_NONE) {
		usewindow = true;
#if defined(ANDROID)
		window = new gAndroidWindow();
#elif TARGET_OS_IPHONE || TARGET_OS_SIMULATOR
        window = new gIOSWindow();
#else
		window = new gGLFWWindow();
#endif
		window->setEventHandler(eventhandler);
	} else {
		usewindow = false;
		window = nullptr;
		setTargetFramerate(INT_MAX);
	}

	isguiapp = false;
	if(windowMode == G_WINDOWMODE_GUIAPP || windowMode == G_WINDOWMODE_FULLSCREENGUIAPP) isguiapp = true;
	if(isguiapp) guiappthread = new gGUIAppThread(baseApp);
}

gAppManager::~gAppManager() {
	stopUpdateThread();
	gBaseGUIObject::cleanupResources();
	// This will ask to stop and wait for it to complete
	// Then it will delete all the resources it holds
	delete guiappthread;
    delete canvasmanager;
    delete guimanager;
    delete window;
    delete inputmanager;
    inputmanager = nullptr;
    gRenderObject::destroyRenderer();
}

gGUIAppThread* gAppManager::getGUIAppThread() {
	return guiappthread;
}

void gAppManager::setup() {
    if(setupcomplete) {
        return;
    }
    // gApp::setup() only creates the canvas and hands it to the canvas manager, so
    // it is backend agnostic and runs under Vulkan too. The canvas' own setup() -
    // which loads images and other OpenGL resources - is still driven separately by
    // the canvas manager, and stays the developer's responsibility to keep Vulkan
    // safe until the Vulkan drawing path exists.
    app->setup();
    setupcomplete = true;
}

void gAppManager::runApp() {
	initialize();
	setup();
	if(isguiapp) guiappthread->start();
	loop();
	stop();
}

void gAppManager::initialize() {
    if(initialized || loopmode == G_LOOPMODE_NONE) {
		app->start();
        return;
    }
	deltatime = AppClockDuration(0);

	if(usewindow) {
		window->initialize(width, height, windowmode, isresizable);
		window->setTitle(appname);
		// Update size
		width = window->getWidth();
		height = window->getHeight();
		if(unitwidth == 0) {
			unitwidth = this->width;
		}
		if(unitheight == 0) {
			unitheight = this->height;
		}
		// Create renderer
		gRenderObject::createRenderer(renderengine);
		// setMultiSampling() may be called before initialize(), while no renderer
		// exists yet. Apply the remembered request as soon as the backend is ready.
		renderer->setMultiSampling(requestedmultisampling);
		// The GUI draws through the renderer's backend independent 2D entry points,
		// so its resources load the same way on either backend.
		gBaseGUIObject::initializeResources();
		// Update renderer dimensions
		renderer->setScreenSize(width, height);
		renderer->setUnitScreenSize(unitwidth, unitheight);
		renderer->setScreenScaling(screenscaling);

		// Create managers if not created
		if(!guimanager) {
			guimanager = new gGUIManager(app, renderer->getWidth(), renderer->getHeight());
			guimanager->getCurrentFrame()->getRenderer()->updateLights();
		}
	}
    initialized = true;
    initializedbefore = true;
    app->start();
}

void gAppManager::loop() {

    if(loopmode == G_LOOPMODE_NONE) {
        return;
    }

#ifdef DEBUG
    if(usewindow) {
		assert(window);
//        assert(renderer);
    }
#endif
    //gLogi("gAppManager") << "starting loop";
    isrunning = true;
    if(stepmode == STEPMODE_TIME) startUpdateThread();
#if defined(ANDROID) || TARGET_OS_IPHONE || TARGET_OS_SIMULATOR
	// Android and iOS drive the app through initialize()/setup()/loop() directly
	// instead of runApp(), so the GUI app thread must also be started here. The
	// desktop platforms reach this function through runApp(), which has already
	// started it, so the call is confined here rather than changing their
	// startup path. (On iOS this function runs once, from setup().)
	if(isguiapp && guiappthread) guiappthread->start();
#endif
	starttime = AppClock::now();

#ifdef ANDROID
	// This ensures the resize function is called before calling setup for the canvas when
	// device orientation is changed.
	while(delayedresize) {
		executeQueue();
	}
#endif

#ifdef EMSCRIPTEN
	emscripten_set_main_loop(emscriptenTick, 0, true);
#endif
#if !(TARGET_OS_IPHONE || TARGET_OS_SIMULATOR || EMSCRIPTEN)
    while (isrunning && (!usewindow || !window->getShouldClose())) {
        // Delta time calculations
        endtime = AppClock::now();
        deltatime = endtime - starttime;
        totaltime += deltatime.count();
        starttime = endtime;
		totalupdates++;

        tick();

        if(totaltime >= 1'000'000'000) {
        	framerate = totalupdates;
            totaltime = 0;
            totalupdates = 0;
            totaldraws = 0;
        }

        if(!usewindow || !window->vsync) {
            double sleepTime = (targettimestep - (AppClock::now() - starttime)).count() / 1'000'000'000.0;
            if(sleepTime > 0) {
                preciseSleep(sleepTime);
            }
        }
    }
    //gLogi("gAppManager") << "stopping loop";
    stopUpdateThread();
    app->stop();
    if(usewindow) {
        window->close();
    }
    initialized = false;
#endif // !(TARGET_OS_IPHONE || TARGET_OS_SIMULATOR)
}

#ifdef EMSCRIPTEN
void gAppManager::emscriptenLoop() {
	if (!isrunning || (usewindow && window->getShouldClose())) {
		emscripten_cancel_main_loop();

		app->stop();
		gRenderObject::destroyRenderer();
		if(usewindow) {
			window->close();
		}
		initialized = false;
		return;
	}

	// Delta time calculations
	endtime = AppClock::now();
	deltatime = endtime - starttime;
	totaltime += deltatime.count();
	starttime = endtime;

	tick();

	if(totaltime >= 1'000'000'000) {
		totaltime = 0;
		totalupdates = 0;
		totaldraws = 0;
	}

	if(!usewindow || !window->vsync) {
		double sleepTime = (targettimestep - (AppClock::now() - starttime)).count() / 1'000'000'000.0;
		if(sleepTime > 0) {
			preciseSleep(sleepTime);
		}
	}
}
#endif

void gAppManager::stop() {
    isrunning = false;
}

std::string gAppManager::getAppName() {
	return appname;
}

gCanvasManager* gAppManager::getCanvasManager() {
	return canvasmanager;
}

gGUIManager* gAppManager::getGUIManager() {
	return guimanager;
}

int gAppManager::getLoopMode() {
	return loopmode;
}

bool gAppManager::isWindowFocused() {
	return iswindowfocused;
}

bool gAppManager::callEvent(gEvent& event) {
	eventhandler(event);
	return event.ishandled;
}

void gAppManager::setWindowSize(int width, int height) {
	window->setWindowSize(width, height);
}

void gAppManager::setWindowResizable(bool isResizable) {
	window->setWindowResizable(isResizable);
}

void gAppManager::setWindowSizeLimits(int minWidth, int minHeight, int maxWidth, int maxHeight) {
	window->setWindowSizeLimits(minWidth, minHeight, maxWidth, maxHeight);
}

void gAppManager::setScreenSize(int width, int height) {
	G_PROFILE_ZONE_SCOPED_N("gAppManager::setScreenSize()");
	G_PROFILE_ZONE_VALUE(width);
	G_PROFILE_ZONE_VALUE(height);
#if defined(ANDROID) || defined(IOS)
	// Surface recreation can briefly report an empty drawable. Keep the last
	// valid logical layout until the platform delivers the replacement surface.
	if(width <= 0 || height <= 0) return;
#endif
	if(screenscaling == G_SCREENSCALING_AUTO_ONCE
#if defined(ANDROID) || defined(IOS)
			&& !isguiapp
#endif
	) {
		// We don't want to update the unitresolution, that's why its setting directly. gAppManager needs to be a friend of gRenderer to do this.
		renderer->unitwidth = renderer->scaleX(width);
		renderer->unitheight = renderer->scaleY(height);
	}
	renderer->setScreenSize(width, height);
#if defined(ANDROID) || defined(IOS)
	if(isguiapp && screenscaling >= G_SCREENSCALING_AUTO && unitwidth > 0 && unitheight > 0) {
		// Match the logical GUI aspect to the current mobile surface while
		// preserving the app's short-edge design unit. This must run after
		// setScreenSize(), which resets the 2D projection to physical dimensions.
		const int shortedge = std::min(unitwidth, unitheight);
		const bool islandscape = width > height;
		const int logicalwidth = islandscape
				? (width * shortedge + height / 2) / height
				: shortedge;
		const int logicalheight = islandscape
				? shortedge
				: (height * shortedge + width / 2) / width;
		renderer->setUnitScreenSize(logicalwidth, logicalheight);
	}
#endif
    if(iscanvasset && canvasmanager->getCurrentCanvas()) {
	    canvasmanager->getCurrentCanvas()->windowResized(renderer->getWidth(), renderer->getHeight());
    }
    if(iscanvasset && guimanager != nullptr && guimanager->isframeset) {
	    guimanager->windowResized(renderer->getWidth(), renderer->getHeight());
    }
}

void gAppManager::setCurrentCanvas(gBaseCanvas* canvas) {
    std::lock_guard<std::recursive_mutex> lock(gamestatemutex);
    canvasmanager->setCurrentCanvas(canvas);
    iscanvasset = true;
}

gBaseCanvas* gAppManager::getCurrentCanvas() {
    return canvasmanager->getCurrentCanvas();
}

void gAppManager::setStepMode(int stepMode) {
    stepmode = stepMode;
}

int gAppManager::getStepMode() {
    return stepmode;
}

void gAppManager::setUpdateTargetRate(int rate) {
    updatetargetrate = rate;
    updatetargettimestep = AppClockDuration(1'000'000'000 / (updatetargetrate + 1));
}

int gAppManager::getUpdateTargetRate() {
    return updatetargetrate;
}

void gAppManager::setTargetFramerate(int framerate) {
    targetframerate = framerate;
	updateTime();
}

int gAppManager::getTargetFramerate() {
    return targetframerate;
}

int gAppManager::getFramerate() {
    return framerate;
}

int gAppManager::getUpdateFramerate() {
    return updaterate;
}

void gAppManager::enableVsync() {
    window->setVsync(true);
	if(renderengine == G_RENDERER_VK && renderer != nullptr) {
		static_cast<gVKRenderEngine*>(renderer)->setVsync(true);
	}
}

void gAppManager::disableVsync() {
    window->setVsync(false);
	if(renderengine == G_RENDERER_VK && renderer != nullptr) {
		static_cast<gVKRenderEngine*>(renderer)->setVsync(false);
	}
}

void gAppManager::setMultiSampling(int samples) {
	requestedmultisampling = samples < 1 ? 1 : samples;
	if(renderer != nullptr) renderer->setMultiSampling(requestedmultisampling);
}

int gAppManager::getMultiSampling() const {
	// Before initialization there is no achieved device value yet; report the
	// request that will be applied when the renderer is created.
	if(renderer == nullptr) return requestedmultisampling;
	return renderer->getMultiSampling();
}

void gAppManager::setCurrentGUIFrame(gGUIFrame *guiFrame) {
    guimanager->setCurrentFrame(guiFrame);
}

double gAppManager::getElapsedTime() {
    if(stepmode == STEPMODE_TIME && std::this_thread::get_id() == updatethreadid.load()) {
        return updateelapsedtime.count() / 1'000'000'000.0;
    }
    return deltatime.count() / 1'000'000'000.0;
}

void gAppManager::setClipboardString(const std::string &clipboard) {
    window->setClipboardString(clipboard);
}

std::string gAppManager::getClipboardString() {
    return window->getClipboardString();
}

void gAppManager::setCursor(int cursorId) {
    window->setCursor(cursorId);
}

void gAppManager::setCursorMode(gCursorMode cursorMode) {
    window->setCursorMode(cursorMode);
}

gCursorMode gAppManager::getCursorMode() {
	return window->getCursorMode();
}

void gAppManager::setCustomCursor(gImage& image, int hotspotX, int hotspotY){
	window->setCustomCursor(image, hotspotX, hotspotY);
}

void gAppManager::setWindowIcon(std::string pngFullpath) {
	window->setIcon(pngFullpath);
}

void gAppManager::setWindowIcon(unsigned char* imageData, int w, int h) {
	window->setIcon(imageData, w, h);
}

void gAppManager::setWindowTitle(const std::string& windowTitle) {
	window->setTitle(windowTitle);
}

bool gAppManager::isJoystickConnected(int joystickId) {
    if(joystickId >= maxjoysticknum) return false;
    return joystickconnected[joystickId];
}

int gAppManager::getJoystickAxesCount(int joystickId) {
    return joystickaxecount;
}

const float* gAppManager::getJoystickAxes(int joystickId) {
    if(joystickId >= maxjoysticknum || !isjoystickenabled || !joystickconnected[joystickId]) {
        return nullptr;
    }
    return window->getJoystickAxes(joystickId, &joystickaxecount);
}

bool gAppManager::isGamepadButtonPressed(int joystickId, int buttonId) {
    if(joystickId >= maxjoysticknum || !isjoystickenabled || !joystickconnected[joystickId]) {
        return false;
    }
    return window->isGamepadButtonPressed(joystickId, buttonId);
}

std::string gAppManager::getANSILocale() {
	return ansilocale;
}

#ifdef ANDROID
void gAppManager::setDeviceOrientation(DeviceOrientation orientation) {
	if(!isrunning) {
		gAndroidUtil::setDeviceOrientation(orientation);
		delayedresize = true;
	} else {
		gAndroidUtil::setDeviceOrientation(orientation);
	}
}
#endif

void gAppManager::tick() {
	G_PROFILE_FRAME_MARK();
    if(!usewindow) {
		G_PROFILE_ZONE_SCOPED_N("gAppManager::tick(): Non Window Update");
        app->update();
    	for (gBaseComponent*& component : gBaseComponent::usedcomponents) {
    		component->update();
    	}
		{
			std::lock_guard<std::recursive_mutex> lock(gamestatemutex);
			executeQueue();
		}
        return;
    }

    // Under Vulkan the engine's OpenGL geometry path stays disabled, but the app's
    // Updates run first, then the frame is opened and the canvas draws into it.
    // beginFrame() only acquires the image and opens the command buffer; the render
    // pass itself is begun lazily on the first draw (or in endFrame), so a
    // clearColor() call at the top of draw() still sets the colour the pass clears
    // to, and any geometry recorded afterwards lands inside that same pass.
    if(renderengine == G_RENDERER_VK) {
        {
            std::lock_guard<std::recursive_mutex> lock(gamestatemutex);
            if(canvasmanager) canvasmanager->update();
            if(stepmode == STEPMODE_FRAME) {
                stepUpdate();
            }

            gBaseCanvas* vkcanvas = (canvasmanager && !isguiapp) ? canvasmanager->getCurrentCanvas() : nullptr;
            if(renderer != nullptr && renderer->beginFrame()) {
                // The scene is drawn once per render pass, the same way the OpenGL loop
                // below does it. renderpassnum is 1 normally and 2 once gShadowMap has
                // been activated: pass 0 fills the shadow map from the light's point of
                // view, pass 1 shades the result to the screen. The canvas is unaware of
                // this and simply draws itself twice; what changes between the two is
                // which render pass the backend has open.
                for(int i = 0; i < renderpassnum; i++) {
                    renderpassno = i;
                    const bool shadowpass = renderpassnum > 1 && i == 0;
                    if(shadowpass && !renderer->beginShadowPass()) continue;
                    if(vkcanvas) vkcanvas->draw();
                    renderer->flushQueuedDraws();
                    if(shadowpass) renderer->endShadowPass();
                }
                renderpassno = 0;
                if(guimanager) guimanager->draw();
                renderer->endFrame();
                totaldraws++;
            }
        }
        if(inputmanager) inputmanager->update();
        window->update();
        {
            std::lock_guard<std::recursive_mutex> lock(gamestatemutex);
            executeQueue();
        }
        return;
    }

    {
    	std::lock_guard<std::recursive_mutex> lock(gamestatemutex);

    	if(canvasmanager) canvasmanager->update();
    	if(stepmode == STEPMODE_FRAME) {
    		stepUpdate();
    	}

    	gBaseCanvas* canvas = nullptr;
    	if(!isguiapp && canvasmanager) {
    		canvas = canvasmanager->getCurrentCanvas();
    	}

    	if(window->isRendering()) {
    		if(!isguiapp) {
				if(canvas) {
					canvas->clearBackground();
					for (int i = 0; i < renderpassnum; i++) {
						G_PROFILE_ZONE_SCOPED_N("gGUIManager::tick(): Render Pass");
						G_PROFILE_ZONE_VALUE(i);
						renderpassno = i;
						gBaseCanvas::getRenderer()->updateScene();
						canvas->draw();
					}
				}
    		}
			if(guimanager) guimanager->draw();
        	totaldraws++;
    	}
    }
	if(inputmanager) inputmanager->update();
	if(usewindow) window->update();
	{
		std::lock_guard<std::recursive_mutex> lock(gamestatemutex);
		executeQueue();
	}
}

void gAppManager::stepUpdate() {
    if(guimanager) guimanager->update();
    if(!isguiapp) {
		G_PROFILE_ZONE_SCOPED_N("gAppManager::stepUpdate(): App Update");
    	app->update();
    }
    {
		G_PROFILE_ZONE_SCOPED_N("gAppManager::stepUpdate(): Components Update");
    	for(gBaseComponent*& component : gBaseComponent::usedcomponents) {
    		component->update();
    	}
    }
    {
		G_PROFILE_ZONE_SCOPED_N("gAppManager::stepUpdate(): Plugins Update");
    	for(gBasePlugin*& component : gBasePlugin::usedplugins) {
    		component->update();
    	}
    }
    if(!isguiapp && canvasmanager) {
		gBaseCanvas* canvas = canvasmanager->getCurrentCanvas();
		if(canvas) {
			G_PROFILE_ZONE_SCOPED_N("gAppManager::stepUpdate(): Canvas Update");
			canvas->update();
		}
    }
}

void gAppManager::startUpdateThread() {
	if(isupdatethreadrunning) return;
	isupdatethreadrunning = true;
	updatethread = std::thread(&gAppManager::updateThreadFunction, this);
}

void gAppManager::stopUpdateThread() {
	if(!isupdatethreadrunning) return;
	isupdatethreadrunning = false;
	if(updatethread.joinable()) updatethread.join();
}

void gAppManager::updateThreadFunction() {
	updatethreadid = std::this_thread::get_id();
	AppClockTimePoint updatestarttime = AppClock::now();
	AppClockTimePoint updateendtime;

	while(isupdatethreadrunning) {
		updateendtime = AppClock::now();
		updateelapsedtime = updateendtime - updatestarttime;
		updatetotaltime += updateelapsedtime.count();
		updatestarttime = updateendtime;
		totalupdatesforups++;

		{
			std::lock_guard<std::recursive_mutex> lock(gamestatemutex);
			stepUpdate();
		}

		if(updatetotaltime >= 1'000'000'000) {
			updaterate = totalupdatesforups;
			updatetotaltime = 0;
			totalupdatesforups = 0;
		}

		double sleeptime = (updatetargettimestep - (AppClock::now() - updatestarttime)).count() / 1'000'000'000.0;
		if(sleeptime > 0) {
			preciseSleep(sleeptime);
		}
	}
}

void gAppManager::onEvent(gEvent& event) {
    if(event.ishandled) return;

    gEventDispatcher dispatcher(event);
    dispatcher.dispatch<gWindowResizeEvent>(G_BIND_FUNCTION(onWindowResizedEvent));
    dispatcher.dispatch<gWindowScaleChangedEvent>(G_BIND_FUNCTION(onWindowScaleChangedEvent));
    dispatcher.dispatch<gCharTypedEvent>(G_BIND_FUNCTION(onCharTypedEvent));
    dispatcher.dispatch<gKeyPressedEvent>(G_BIND_FUNCTION(onKeyPressedEvent));
    dispatcher.dispatch<gKeyReleasedEvent>(G_BIND_FUNCTION(onKeyReleasedEvent));
    dispatcher.dispatch<gMouseMovedEvent>(G_BIND_FUNCTION(onMouseMovedEvent));
    dispatcher.dispatch<gMouseButtonPressedEvent>(G_BIND_FUNCTION(onMouseButtonPressedEvent));
    dispatcher.dispatch<gMouseButtonReleasedEvent>(G_BIND_FUNCTION(onMouseButtonReleasedEvent));
    dispatcher.dispatch<gWindowMouseEnterEvent>(G_BIND_FUNCTION(onWindowMouseEnterEvent));
    dispatcher.dispatch<gWindowMouseExitEvent>(G_BIND_FUNCTION(onWindowMouseExitEvent));
    dispatcher.dispatch<gMouseScrolledEvent>(G_BIND_FUNCTION(onMouseScrolledEvent));
    dispatcher.dispatch<gWindowFocusEvent>(G_BIND_FUNCTION(onWindowFocusEvent));
    dispatcher.dispatch<gWindowLoseFocusEvent>(G_BIND_FUNCTION(onWindowLoseFocusEvent));
    dispatcher.dispatch<gJoystickConnectEvent>(G_BIND_FUNCTION(onJoystickConnectEvent));
    dispatcher.dispatch<gJoystickDisconnectEvent>(G_BIND_FUNCTION(onJoystickDisconnectEvent));
    dispatcher.dispatch<gAppPauseEvent>(G_BIND_FUNCTION(onAppPauseEvent));
    dispatcher.dispatch<gAppResumeEvent>(G_BIND_FUNCTION(onAppResumeEvent));
#if GLIST_ANDROID || GLIST_IOS || GLIST_WEB
    dispatcher.dispatch<gDeviceOrientationChangedEvent>(G_BIND_FUNCTION(onDeviceOrientationChangedEvent));
    dispatcher.dispatch<gTouchEvent>(G_BIND_FUNCTION(onTouchEvent));
#endif
    if(canvasmanager && getCurrentCanvas()) getCurrentCanvas()->onEvent(event);
	for (gBaseComponent*& component : gBaseComponent::usedcomponents) {
		component->onEvent(event);
	}
	for (gBasePlugin*& component : gBasePlugin::usedplugins) {
		component->onEvent(event);
	}
	for (gEventHook*& hook : gEventHook::hooks) {
		hook->onEvent(event);
	}
}

bool gAppManager::onWindowResizedEvent(gWindowResizeEvent& event) {
    if(!canvasmanager || !initialized || (!getCurrentCanvas() && !canvasmanager->getTempCanvas())) {
        return true;
    }
#ifdef ANDROID
    // setScreenSize relayouts GUI frames. Choose the logical dimensions before
    // that relayout so a rotated scrollable never receives the old viewport.
    // The EGL surface is authoritative here: Android can deliver an orientation
    // callback before the new surface size is available.
    delayedresize = false;
    olddeviceorientation = deviceorientation;
#endif
    setScreenSize(event.getWidth(), event.getHeight());
    return false;
}

bool gAppManager::onWindowScaleChangedEvent(gWindowScaleChangedEvent& event) {
	if(!canvasmanager || !initialized || (!getCurrentCanvas() && !canvasmanager->getTempCanvas())) {
		return true;
	}
	renderer->width = event.getWidth();
	renderer->height = event.getHeight();
	if(screenscaling == G_SCREENSCALING_AUTO_ONCE) {
		renderer->unitwidth = renderer->width / event.getScaleX();
		renderer->unitheight = renderer->height / event.getScaleY();
	}
	return false;
}

bool gAppManager::onCharTypedEvent(gCharTypedEvent& event) {
//	if (!canvasmanager || !getCurrentCanvas()) return true;
    if(guimanager != nullptr && guimanager->isframeset) guimanager->charPressed(event.getCharacter());
    for (gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->charPressed(event.getCharacter());
    if(canvasmanager && getCurrentCanvas()) getCurrentCanvas()->charPressed(event.getCharacter());
    return false;
}

bool gAppManager::onKeyPressedEvent(gKeyPressedEvent& event) {
//    if (!canvasmanager || !getCurrentCanvas()) return true;
    if(guimanager != nullptr && guimanager->isframeset) guimanager->keyPressed(event.getKeyCode());
    for (gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->keyPressed(event.getKeyCode());
    if(canvasmanager && getCurrentCanvas()) getCurrentCanvas()->keyPressed(event.getKeyCode());
    return false;
}

bool gAppManager::onKeyReleasedEvent(gKeyReleasedEvent& event) {
//    if (!canvasmanager || !getCurrentCanvas()) return true;
    if(guimanager != nullptr && guimanager->isframeset) guimanager->keyReleased(event.getKeyCode());
    for (gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->keyReleased(event.getKeyCode());
    if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->keyReleased(event.getKeyCode());
    return false;
}

bool gAppManager::onMouseMovedEvent(gMouseMovedEvent& event) {
//    if (!canvasmanager || !getCurrentCanvas()) return true;
    int xpos = event.getX();
    int ypos = event.getY();
    if(renderer->getScreenScaling() >= G_SCREENSCALING_AUTO) {
        xpos = gRenderer::scaleX(event.getX());
        ypos = gRenderer::scaleY(event.getY());
    }
    if(mousebuttonstate) {
        if(guimanager != nullptr && guimanager->isframeset) guimanager->mouseDragged(xpos, ypos, mousebuttonstate);
        for(gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mouseDragged(xpos, ypos, mousebuttonstate);
        if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mouseDragged(xpos, ypos, mousebuttonstate);
    } else {
        if(guimanager != nullptr && guimanager->isframeset) guimanager->mouseMoved(xpos, ypos);
        for(gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mouseMoved(xpos, ypos);
        if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mouseMoved(xpos, ypos);
    }
    return false;
}

bool gAppManager::onMouseButtonPressedEvent(gMouseButtonPressedEvent& event) {
//    if (!canvasmanager || !getCurrentCanvas()) return true;
    mousebuttonpressed[event.getMouseButton()] = true;
    mousebuttonstate |= pow(2, event.getMouseButton() + 1);
    int xpos = event.getX();
    int ypos = event.getY();
    if(gRenderer::getScreenScaling() >= G_SCREENSCALING_AUTO) {
        xpos = gRenderer::scaleX(event.getX());
        ypos = gRenderer::scaleY(event.getY());
    }
    if(guimanager != nullptr && guimanager->isframeset) guimanager->mousePressed(xpos, ypos, event.getMouseButton());
    for(gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mousePressed(xpos, ypos, event.getMouseButton());
    if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mousePressed(xpos, ypos, event.getMouseButton());
    return false;
}

bool gAppManager::onMouseButtonReleasedEvent(gMouseButtonReleasedEvent& event) {
//    if (!canvasmanager || !getCurrentCanvas()) return true;
    mousebuttonpressed[event.getMouseButton()] = false;
    mousebuttonstate &= ~pow(2, event.getMouseButton() + 1);
    int xpos = event.getX();
    int ypos = event.getY();
    if(gRenderer::getScreenScaling() > G_SCREENSCALING_AUTO) {
        xpos = gRenderer::scaleX(event.getX());
        ypos = gRenderer::scaleY(event.getY());
    }
    if(guimanager != nullptr && guimanager->isframeset) guimanager->mouseReleased(xpos, ypos, event.getMouseButton());
    for(gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mouseReleased(xpos, ypos, event.getMouseButton());
    if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mouseReleased(xpos, ypos, event.getMouseButton());
    return false;
}

bool gAppManager::onWindowMouseEnterEvent(gWindowMouseEnterEvent& event) {
//    if(!canvasmanager || !getCurrentCanvas()) return true;
    ismouseentered = true;
    for(gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mouseEntered();
    if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mouseEntered();
    return false;
}

bool gAppManager::onWindowMouseExitEvent(gWindowMouseExitEvent& event) {
//    if(!canvasmanager || !getCurrentCanvas()) return true;
    ismouseentered = false;
    for(gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mouseExited();
    if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mouseExited();
    return false;
}

bool gAppManager::onMouseScrolledEvent(gMouseScrolledEvent& event) {
//    if (!canvasmanager || !getCurrentCanvas()) return true;
    if(guimanager != nullptr && guimanager->isframeset) guimanager->mouseScrolled(event.getOffsetX(), event.getOffsetY());
    for (gBasePlugin*& plugin : gBasePlugin::usedplugins) plugin->mouseScrolled(event.getOffsetX(), event.getOffsetY());
    if(canvasmanager && getCurrentCanvas()) canvasmanager->getCurrentCanvas()->mouseScrolled(event.getOffsetX(), event.getOffsetY());
    return false;
}

bool gAppManager::onWindowFocusEvent(gWindowFocusEvent& event) {
    iswindowfocused = true;
    return false;
}

bool gAppManager::onWindowLoseFocusEvent(gWindowLoseFocusEvent& event) {
    iswindowfocused = false;
    return false;
}

bool gAppManager::onJoystickConnectEvent(gJoystickConnectEvent& event) {
    if(event.getJoystickId() >= maxjoysticknum) return true;

    joystickconnected[event.getJoystickId()] = true;
    isjoystickenabled = true;
    if (!canvasmanager || !getCurrentCanvas()) return true;
    canvasmanager->getCurrentCanvas()->joystickConnected(event.getJoystickId(), event.isGamepad(), true);
    return false;
}

bool gAppManager::onJoystickDisconnectEvent(gJoystickDisconnectEvent& event) {
    if(event.getJoystickId() >= maxjoysticknum) return true;

    bool wasgamepad = joystickconnected[event.getJoystickId()];
    joystickconnected[event.getJoystickId()] = false;
    isjoystickenabled = false;
    // If at least one joystick is connected
    for(int i = 0; i < maxjoysticknum; i++) {
        if(joystickconnected[event.getJoystickId()]) {
            isjoystickenabled = true;
            break;
        }
    }
    if (!canvasmanager || !getCurrentCanvas()) return true;
    canvasmanager->getCurrentCanvas()->joystickConnected(event.getJoystickId(), wasgamepad, false);
    return false;
}

#if GLIST_IOS
void gAppManager::iosLoop()
{
    if(!(isrunning && (!usewindow || !window->getShouldClose())))
    {
        app->stop();
        if(usewindow) {
            window->close();
        }
        initialized = false;
        return;
    }
    
    // Delta time calculations
    endtime = AppClock::now();
    deltatime = endtime - starttime;
    totaltime += deltatime.count();
    starttime = endtime;
	totalupdates++;

    tick();

    if(totaltime >= 1'000'000'000) {
    	framerate = totalupdates;
        totaltime = 0;
        totalupdates = 0;
        totaldraws = 0;
    }

    if(!usewindow || !window->vsync) {
        double sleepTime = (targettimestep - (AppClock::now() - starttime)).count() / 1'000'000'000.0;
        if(sleepTime > 0) {
            preciseSleep(sleepTime);
        }
    }
    //gLogi("gAppManager") << "stopping loop";
}
#endif // GLIST_IOS

bool gAppManager::onAppPauseEvent(gAppPauseEvent& event) {
    submitToMainThread([this]() {
		if (app) {
			app->pause();
		}
		if(canvasmanager && getCurrentCanvas()) {
			getCurrentCanvas()->pause();
		}
	});
    return false;
}

bool gAppManager::onAppResumeEvent(gAppResumeEvent& event) {
    submitToMainThread([this]() {
		// The time away is not a frame of the app.
		starttime = AppClock::now();
		if (app) {
			app->resume();
		}
		if(canvasmanager && getCurrentCanvas()) {
			getCurrentCanvas()->resume();
		}
	});
    return false;
}

#if GLIST_ANDROID || GLIST_IOS || GLIST_WEB
bool gAppManager::onDeviceOrientationChangedEvent(gDeviceOrientationChangedEvent& event) {
	deviceorientation = event.getOrientation();
    if(canvasmanager && getCurrentCanvas()) {
		getCurrentCanvas()->deviceOrientationChanged(event.getOrientation());
    }
    return false;
}

bool gAppManager::onTouchEvent(gTouchEvent& event) {
	// A GUI application owns its touch interpretation.  The application manager
	// only converts the platform event into the existing GUI mouse contract; it
	// deliberately carries no page-scroll state or gesture policy.
	if(isguiapp && guimanager && guimanager->isframeset && event.getInputCount() > 0) {
		int inputindex = event.getActionIndex();
		const ActionType action = event.getAction();
		if (action == ACTIONTYPE_MOVE) {
			inputindex = 0;
		}
		if(inputindex >= 0 && inputindex < event.getInputCount()) {
			TouchInput& input = event.getInputs()[inputindex];
			int x = input.x;
			int y = input.y;
			if(gRenderer::getScreenScaling() > G_SCREENSCALING_NONE) {
				x = gRenderer::scaleX(x);
				y = gRenderer::scaleY(y);
			}
			if(guimanager && guimanager->isframeset) {
				if(action == ACTIONTYPE_POINTER_DOWN || action == ACTIONTYPE_DOWN) {
					guimanager->mouseMoved(x, y);
					guimanager->mousePressed(x, y, 0);
				} else if(action == ACTIONTYPE_MOVE) {
					guimanager->mouseDragged(x, y, 0);
				} else if(action == ACTIONTYPE_POINTER_UP || action == ACTIONTYPE_UP
						|| action == ACTIONTYPE_CANCEL || action == ACTIONTYPE_OUTSIDE) {
					guimanager->mouseReleased(x, y, 0);
				}
			}
			return false;
		}
	}

	if(canvasmanager && getCurrentCanvas()) {
		auto* target = getCurrentCanvas();
		if (event.getAction() == ACTIONTYPE_POINTER_DOWN || (event.getInputCount() == 1 && event.getAction() == ACTIONTYPE_DOWN)) {
			int inputindex = event.getActionIndex();
			TouchInput& input = event.getInputs()[inputindex];
			int x = input.x;
			int y = input.y;
			if(gRenderer::getScreenScaling() > G_SCREENSCALING_NONE) {
				x = gRenderer::scaleX(x);
				y = gRenderer::scaleY(y);
			}
			target->touchPressed(x, y, input.fingerid);
		} else if (event.getAction() == ACTIONTYPE_POINTER_UP || (event.getInputCount() == 1 && event.getAction() == ACTIONTYPE_UP)) {
			int inputindex = event.getActionIndex();
			TouchInput& input = event.getInputs()[inputindex];
			int x = input.x;
			int y = input.y;
			if(gRenderer::getScreenScaling() > G_SCREENSCALING_NONE) {
				x = gRenderer::scaleX(x);
				y = gRenderer::scaleY(y);
			}
			target->touchReleased(x, y, input.fingerid);
		} else if (event.getAction() == ACTIONTYPE_MOVE) {
#ifdef ANDROID
			// ACTION_MOVE batches every active pointer into one event instead of
			// identifying a single one via actionIndex (unlike DOWN/UP), so all
			// inputs must be forwarded or additional fingers stop moving.
			for(int i = 0; i < event.getInputCount(); i++) {
				TouchInput& input = event.getInputs()[i];
				int x = input.x;
				int y = input.y;
				if(gRenderer::getScreenScaling() > G_SCREENSCALING_NONE) {
					x = gRenderer::scaleX(x);
					y = gRenderer::scaleY(y);
				}
				target->touchMoved(x, y, input.fingerid);
			}
#else
			int inputindex = event.getActionIndex();
			TouchInput& input = event.getInputs()[inputindex];
			int x = input.x;
			int y = input.y;
			if(gRenderer::getScreenScaling() > G_SCREENSCALING_NONE) {
				x = gRenderer::scaleX(x);
				y = gRenderer::scaleY(y);
			}
			target->touchMoved(x, y, input.fingerid);
#endif
		}
	}
	return false;
}

#endif

void gAppManager::updateTime() {
	targettimestep = AppClockDuration(1'000'000'000 / (targetframerate + 1));
}

void gAppManager::submitToMainThread(std::function<void()> fn) {
    std::unique_lock<std::mutex> lock(mainthreadqueuemutex);
    mainthreadqueue.emplace_back(fn);
}

void gAppManager::executeQueue() {
	G_PROFILE_ZONE_SCOPED_N("gAppManager::executeQueue()");
	std::vector<std::function<void()>> localqueue;
	{
		std::unique_lock<std::mutex> lock(mainthreadqueuemutex);
		localqueue = std::move(mainthreadqueue);
		mainthreadqueue.clear();
	}
	for (auto& func : localqueue) {
		func();
	}
}

void gAppManager::preciseSleep(double seconds) {
	G_PROFILE_ZONE_SCOPED_N("gAppManager::preciseSleep()");
#if defined(ANDROID) || defined(IOS)
	// No-op on mobile. eglSwapBuffers handles vsync throttling natively.
#else
    double estimate = 5e-3;
    double mean = 5e-3;
    double m2 = 0;
    double count = 1;
    double observed = 0;
    double delta = 0;
    double stddev = 0;

    while (seconds > estimate) {
        AppClockTimePoint start = AppClock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        AppClockTimePoint end = AppClock::now();

        observed = (end - start).count() / 1'000'000'000.0;
        seconds -= observed;

        count++;
        delta = observed - mean;
        mean += delta / count;
        m2 += delta * (observed - mean);
        stddev = std::sqrt(m2 / (count - 1));
        estimate = mean + stddev;
    }

    // spin lock
    AppClockTimePoint start = AppClock::now();
    while ((AppClock::now() - start).count() / 1'000'000'000.0 < seconds);
#endif
}

void gAppManager::showKeyboard() {
#ifdef ANDROID
	gAndroidUtil::showKeyboard();
#endif
}

void gAppManager::hideKeyboard() {
#ifdef ANDROID
	gAndroidUtil::hideKeyboard();
#endif
}
