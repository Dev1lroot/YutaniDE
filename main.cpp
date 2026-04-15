#include <X11/Xlib.h>
#include <iostream>
#include "wm.h"
#include "taskbar.h"
#include "hotkeys.h"

int x_error_handler(Display* dpy, XErrorEvent* ev)
{
    char buf[256];
    XGetErrorText(dpy, ev->error_code, buf, sizeof(buf));
    fprintf(stderr, "[X11 ERROR] Opcode: %d, Error: %s, ID: 0x%lx\n", 
            ev->request_code, buf, ev->resourceid);
    return 0; // Не завершать процесс
}

int main()
{
    // Перехват ошибок
    XSetErrorHandler(x_error_handler);
    
    // Получаем дисплей
    Display* display = XOpenDisplay(NULL); 
    
    // Нет дисплея, выходим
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