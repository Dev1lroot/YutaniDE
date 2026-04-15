#include "hotkeys.h"
#include "taskbar.h"
#include "wm.h"
#include <X11/keysym.h>
#include <iostream>

void init_hotkeys(Display* dpy, Window root)
{
    unsigned int win     = Mod4Mask;
    unsigned int ctrl_alt = ControlMask | Mod1Mask;

    auto grab_key = [&](KeySym keysym, unsigned int mask) {
        XGrabKey(dpy, XKeysymToKeycode(dpy, keysym), mask,
                 root, True, GrabModeAsync, GrabModeAsync);
    };

    // Колесо мыши — кнопки 4 (вверх) и 5 (вниз)
    // Win + ScrollUp   → предыдущее окно в таскбаре
    // Win + ScrollDown → следующее окно в таскбаре
    XGrabButton(dpy, 4, win, root, True,
                ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None);
    XGrabButton(dpy, 5, win, root, True,
                ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None);

    // Управление окном
    grab_key(XK_Up,     win);       // Win+Up    — развернуть
    grab_key(XK_Down,   win);       // Win+Down  — свернуть
    grab_key(XK_Delete, ctrl_alt);  // Ctrl+Alt+Del — выход
}

void handle_hotkey(Display* dpy, XEvent& ev)
{
    Window current_win = get_current_focus_win();

    // ── Win + колесо мыши → навигация по таскбару ──────────────────
    if (ev.type == ButtonPress && (ev.xbutton.state & Mod4Mask))
    {
        if (ev.xbutton.button == 4) focus_prev(dpy); // ScrollUp   → назад
        if (ev.xbutton.button == 5) focus_next(dpy); // ScrollDown → вперёд
        return;
    }

    if (ev.type != KeyPress) return;

    KeySym keysym    = XLookupKeysym(&ev.xkey, 0);
    unsigned int state = ev.xkey.state;

    // ── Win+Up / Win+Down → управление окном ───────────────────────
    if ((state & Mod4Mask) && current_win != None)
    {
        if (keysym == XK_Up)
        {
            XWindowAttributes attrs{};
            XGetWindowAttributes(dpy, current_win, &attrs);
            if (attrs.map_state != IsViewable)
                XMapWindow(dpy, current_win);
            maximize_window(dpy, current_win);
        }
        else if (keysym == XK_Down)
        {
            minimize_window(dpy, current_win);
        }
    }

    // ── Ctrl+Alt+Del → выход ────────────────────────────────────────
    else if ((state & ControlMask) && (state & Mod1Mask))
    {
        if (keysym == XK_Delete)
        {
            std::cout << "Yutani DE: Shutting down..." << std::endl;
            exit(0);
        }
    }
}