#include "hotkeys.h"
#include "taskbar.h"
#include "wm.h"
#include <X11/keysym.h>
#include <iostream>

void init_hotkeys(Display* dpy, Window root) {
    // Коды модификаторов: Mod4 = Win, Mod1 = Alt
    unsigned int win = Mod4Mask;
    unsigned int win_alt = Mod4Mask | Mod1Mask;
    unsigned int ctrl_alt = ControlMask | Mod1Mask;

    // Регистрируем комбинации на Root Window
    auto grab = [&](KeySym keysym, unsigned int mask) {
        XGrabKey(dpy, XKeysymToKeycode(dpy, keysym), mask, root, True, GrabModeAsync, GrabModeAsync);
    };

    grab(XK_Left, win_alt);   // Win+Alt+Left
    grab(XK_Right, win_alt);  // Win+Alt+Right
    grab(XK_Up, win);         // Win+Up
    grab(XK_Down, win);       // Win+Down
    grab(XK_Delete, ctrl_alt); // Ctrl+Alt+Del
}

void handle_hotkey(Display* dpy, XEvent& ev) {
    if (ev.type != KeyPress) return;

    KeySym keysym = XLookupKeysym(&ev.xkey, 0);
    unsigned int state = ev.xkey.state;
    Window current_win = get_current_focus_win();

    // 1. Навигация по панели задач (Win+Alt+Left/Right)
    if ((state & Mod4Mask) && (state & Mod1Mask)) {
        if (keysym == XK_Right) {
            focus_next(dpy);
        } else if (keysym == XK_Left) {
            focus_prev(dpy);
        }
    }
    // 2. Управление окном (Win+Up/Down)
    else if ((state & Mod4Mask) && current_win != None) {
        if (keysym == XK_Up) {
            XWindowAttributes attrs;
            XGetWindowAttributes(dpy, current_win, &attrs);
            // Если окно не замаплено (IsUnmapped), значит оно свернуто
            if (attrs.map_state != IsViewable) {
                XMapWindow(dpy, current_win);
            }
            maximize_window(dpy, current_win);
        } 
        else if (keysym == XK_Down) {
            minimize_window(dpy, current_win);
        }
    }
    // 3. Выход (Ctrl+Alt+Delete)
    else if ((state & ControlMask) && (state & Mod1Mask)) {
        if (keysym == XK_Delete) {
            std::cout << "Yutani DE: Shutting down..." << std::endl;
            exit(0);
        }
    }
}