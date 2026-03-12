#ifndef TASKBAR_H
#define TASKBAR_H

#include <X11/Xlib.h>
#include <vector>
#include <string>

struct AppTask {
    Window win;
    std::string name;
};

// Инициализация и системные вызовы
void init_taskbar(Display* dpy, Window root);
void handle_taskbar_click(Display* dpy, XEvent& ev); // Обработка нажатий на панель

// Управление задачами
void add_task(Window win, const char* name);
void remove_task(Window win);

// Навигация и фокус
void focus_next(Display* dpy);
void focus_prev(Display* dpy);
Window get_current_focus_win();

// Вспомогательные функции для координат
Window get_window_at(int click_x); // Определение окна под курсором

// Рендеринг
void draw_taskbar(Display* dpy);

#endif