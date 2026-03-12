#ifndef HOTKEYS_H
#define HOTKEYS_H

#include <X11/Xlib.h>

void init_hotkeys(Display* dpy, Window root);
void handle_hotkey(Display* dpy, XEvent& ev);

#endif