#ifndef TASKBAR_H
#define TASKBAR_H

#include <X11/Xlib.h>
#include <vector>
#include <string>

struct AppTask {
    Window win;
    std::string name;
};

// Initialisation
void init_taskbar(Display* dpy, Window root);

// Dispatches Expose redraws and button-press clicks for the taskbar window.
// Call from the main event loop for every XEvent.
void handle_taskbar_event(Display* dpy, XEvent& ev);

// Task list management
void add_task(Window win, const char* name);
void remove_task(Window win);

// Sync the highlighted taskbar item to match the given client window.
// Call whenever focus changes outside of the taskbar itself.
void set_current_task(Window win);

// Navigation and focus
void focus_next(Display* dpy);
void focus_prev(Display* dpy);
Window get_current_focus_win();

// Returns the client Window under click_x, or None. Pure lookup — no side effects.
Window get_window_at(int click_x);

// Redraw the taskbar and ensure it stays on top
void draw_taskbar(Display* dpy);

#endif
