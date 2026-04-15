#ifndef WM_H
#define WM_H

#include <X11/Xlib.h>

// Основной обработчик событий для WM
void handle_wm_events(Display* dpy, XEvent& ev);

// Функции управления состоянием окна (Win+Up / Win+Down)
void maximize_window(Display* dpy, Window client);
void minimize_window(Display* dpy, Window client);

// Вспомогательная для проверки нажата ли клавиша Win
bool is_win_pressed(Display* dpy);
bool is_main_window(Display* dpy, Window client);
bool is_ignored_window(Display* dpy, Window win);

#endif