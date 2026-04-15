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

// Restore a minimized window (remaps frame + all transient children, updates focus).
void restore_window(Display* dpy, Window client);

// Window classification helpers
bool is_main_window(Display* dpy, Window win);
bool is_ignored_window(Display* dpy, Window win);

// Tiling zones — detected from cursor position while dragging
enum TileZone {
    ZONE_NONE  = 0,
    ZONE_LEFT,   // left half
    ZONE_RIGHT,  // right half
    ZONE_TOP,    // top half
    ZONE_TL,     // top-left quarter
    ZONE_TR,     // top-right quarter
    ZONE_BL,     // bottom-left quarter
    ZONE_BR      // bottom-right quarter
};

// Creates the overlay window used to preview tile zones during drags.
// Call once after init_taskbar, before the event loop.
void init_wm_overlay(Display* dpy);

#endif
