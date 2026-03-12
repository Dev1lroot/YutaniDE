#ifndef TASKBAR_H
#define TASKBAR_H

#include <X11/Xlib.h>
#include <vector>
#include <string>

struct AppTask {
    Window win;
    std::string name;
};

void init_taskbar(Display* dpy, Window root);
void add_task(Window win, const char* name);
void remove_task(Window win);
void focus_next(Display* dpy);
void focus_prev(Display* dpy);
void draw_taskbar(Display* dpy);
Window get_current_focus_win();

#endif