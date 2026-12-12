/*
 * X11Api.h - Lazily dlopen()ed libX11 entry points shared by CLAP and VST3 GUI hosting
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * Private (src/core only) header. Include it AFTER all Qt headers: Xlib defines
 * macros (None, Bool, Status, KeyPress, ...) that clash with Qt identifiers, so
 * they are #undef'd here. libX11 is loaded at runtime so OpenLoops never links
 * against it directly (Wayland-only systems keep working).
 */

#ifndef OPENLOOPS_X11_API_H
#define OPENLOOPS_X11_API_H

#include <type_traits>

#include <QDebug>
#include <QGuiApplication>
#include <QString>

#if !defined(_WIN32) && !defined(__APPLE__) && __has_include(<X11/Xlib.h>)
#define OPENLOOPS_HAS_X11_HEADERS 1
#include <dlfcn.h>
#include <X11/Xlib.h>
#undef None
#undef Bool
#undef Status
#undef KeyPress
#undef KeyRelease
#undef FocusIn
#undef FocusOut
#undef FontChange
#undef CursorShape
#endif

namespace lmms::detail
{

//! True when Qt runs on a Wayland QPA (winId() is then NOT an X11 window id)
inline bool isWaylandPlatform()
{
	return QGuiApplication::instance() != nullptr
		&& QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
}

#ifdef OPENLOOPS_HAS_X11_HEADERS
struct X11Api
{
	void* lib = nullptr;
	int (*initThreads)() = nullptr;
	Display* (*openDisplay)(const char*) = nullptr;
	int (*closeDisplay)(Display*) = nullptr;
	int (*defaultScreen)(Display*) = nullptr;
	Window (*rootWindow)(Display*, int) = nullptr;
	unsigned long (*blackPixel)(Display*, int) = nullptr;
	Window (*createSimpleWindow)(Display*, Window, int, int, unsigned int, unsigned int, unsigned int, unsigned long, unsigned long) = nullptr;
	int (*destroyWindow)(Display*, Window) = nullptr;
	int (*mapWindow)(Display*, Window) = nullptr;
	int (*mapRaised)(Display*, Window) = nullptr;
	int (*unmapWindow)(Display*, Window) = nullptr;
	int (*resizeWindow)(Display*, Window, unsigned int, unsigned int) = nullptr;
	int (*storeName)(Display*, Window, const char*) = nullptr;
	Atom (*internAtom)(Display*, const char*, int) = nullptr;
	int (*setWMProtocols)(Display*, Window, Atom*, int) = nullptr;
	int (*selectInput)(Display*, Window, long) = nullptr;
	int (*changeProperty)(Display*, Window, Atom, Atom, int, int, const unsigned char*, int) = nullptr;
	int (*sendEvent)(Display*, Window, int, long, XEvent*) = nullptr;
	int (*flush)(Display*) = nullptr;
	int (*sync)(Display*, int) = nullptr;
	int (*pending)(Display*) = nullptr;
	int (*nextEvent)(Display*, XEvent*) = nullptr;
	int (*connectionNumber)(Display*) = nullptr;
	int (*(*setErrorHandler)(int (*)(Display*, XErrorEvent*)))(Display*, XErrorEvent*) = nullptr;

	bool loaded() const { return lib != nullptr && openDisplay != nullptr; }

	static int nonFatalXErrorHandler(Display*, XErrorEvent* ev)
	{
		if (ev)
		{
			qWarning() << "Plugin GUI X11 non-fatal error: code=" << static_cast<int>(ev->error_code)
					   << "req=" << static_cast<int>(ev->request_code)
					   << "minor=" << static_cast<int>(ev->minor_code);
		}
		return 0;
	}

	static const X11Api& inst()
	{
		static X11Api api = []() {
			X11Api a;
			a.lib = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
			if (!a.lib) { a.lib = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL); }
			if (!a.lib) { return a; }
			auto loadSym = [&](auto& fn, const char* name) {
				fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(a.lib, name));
			};
			loadSym(a.initThreads, "XInitThreads");
			loadSym(a.openDisplay, "XOpenDisplay");
			loadSym(a.closeDisplay, "XCloseDisplay");
			loadSym(a.defaultScreen, "XDefaultScreen");
			loadSym(a.rootWindow, "XRootWindow");
			loadSym(a.blackPixel, "XBlackPixel");
			loadSym(a.createSimpleWindow, "XCreateSimpleWindow");
			loadSym(a.destroyWindow, "XDestroyWindow");
			loadSym(a.mapWindow, "XMapWindow");
			loadSym(a.mapRaised, "XMapRaised");
			loadSym(a.unmapWindow, "XUnmapWindow");
			loadSym(a.resizeWindow, "XResizeWindow");
			loadSym(a.storeName, "XStoreName");
			loadSym(a.internAtom, "XInternAtom");
			loadSym(a.setWMProtocols, "XSetWMProtocols");
			loadSym(a.selectInput, "XSelectInput");
			loadSym(a.changeProperty, "XChangeProperty");
			loadSym(a.sendEvent, "XSendEvent");
			loadSym(a.flush, "XFlush");
			loadSym(a.sync, "XSync");
			loadSym(a.pending, "XPending");
			loadSym(a.nextEvent, "XNextEvent");
			loadSym(a.connectionNumber, "XConnectionNumber");
			loadSym(a.setErrorHandler, "XSetErrorHandler");
			if (!a.openDisplay || !a.closeDisplay || !a.createSimpleWindow || !a.destroyWindow
				|| !a.mapWindow || !a.resizeWindow || !a.flush || !a.pending || !a.nextEvent
				|| !a.connectionNumber || !a.defaultScreen || !a.rootWindow || !a.blackPixel)
			{
				dlclose(a.lib);
				a = X11Api{};
				return a;
			}
			if (a.initThreads) { a.initThreads(); }
			if (isWaylandPlatform() && a.setErrorHandler)
			{
				a.setErrorHandler(&X11Api::nonFatalXErrorHandler);
			}
			return a;
		}();
		return api;
	}
};
#endif

} // namespace lmms::detail

#endif // OPENLOOPS_X11_API_H
