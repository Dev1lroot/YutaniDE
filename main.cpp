#include <X11/Xlib.h>
#include <cstdio>
#include "wm.h"
#include "taskbar.h"
#include "hotkeys.h"

int main()
{
    XSetErrorHandler(x_error_handler);

    Display* display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "Yutani: cannot open display %s\n", XDisplayName(NULL));
        return 1;
    }

    Window root = DefaultRootWindow(display);

    XSelectInput(display, root,
        SubstructureRedirectMask | SubstructureNotifyMask | KeyPressMask);

    init_hotkeys(display, root);
    init_taskbar(display, root);
    init_wm_overlay(display);

    XEvent ev;
    while (true) {
        XNextEvent(display, &ev);
        handle_hotkey(display, ev);
        handle_wm_events(display, ev);
        handle_taskbar_event(display, ev);
    }

    XCloseDisplay(display);
    return 0;
}
