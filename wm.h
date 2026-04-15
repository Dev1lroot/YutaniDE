#ifndef WM_H
#define WM_H

#include <X11/Xlib.h>

// Shared X error flag — set to true by x_error_handler on any X11 error.
// Reset to false before each guarded X call, then checked after XSync.
extern bool x_error_occurred;

// X11 error handler — logs the error and sets x_error_occurred.
// Install with XSetErrorHandler(x_error_handler) before the event loop.
int x_error_handler(Display* dpy, XErrorEvent* ev);

// Main WM event dispatcher
void handle_wm_events(Display* dpy, XEvent& ev);

// Window state management (Win+Up / Win+Down)
void maximize_window(Display* dpy, Window client);
void minimize_window(Display* dpy, Window client);

// Window classification helpers
bool is_main_window(Display* dpy, Window win);
bool is_ignored_window(Display* dpy, Window win);

#endif
