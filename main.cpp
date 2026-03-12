#include <X11/Xlib.h>
#include <iostream>
#include "wm.h"
#include "taskbar.h"
#include "hotkeys.h"

int main() {
    Display* display = XOpenDisplay(NULL); 
    if (!display) {
        fprintf(stderr, "Yutani: Cannot open display %s\n", XDisplayName(NULL));
        return 1;
    }

    Window root = DefaultRootWindow(display);
    
    // Выбираем события: переподчинение окон и нажатия клавиш
    XSelectInput(display, root, SubstructureRedirectMask | SubstructureNotifyMask | KeyPressMask);

    // Инициализация компонентов
    init_hotkeys(display, root);
    init_taskbar(display, root);

    XEvent ev;
    while (true) {
        XNextEvent(display, &ev);
        handle_hotkey(display, ev);
        handle_wm_events(display, ev);
        draw_taskbar(display);
        handle_taskbar_click(display, ev); // Вот и всё
    }

    XCloseDisplay(display);
    return 0;
}