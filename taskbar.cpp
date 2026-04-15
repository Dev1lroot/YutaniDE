#include "taskbar.h"
#include <X11/Xutil.h>
#include <algorithm>

static Window bar_win;
static std::vector<AppTask> tasks;
static int current_idx = 0;
static int screen_w, screen_h;
const int TASK_WIDTH = 200;
const int BAR_HEIGHT = 40;

void init_taskbar(Display* dpy, Window root) {
    int screen = DefaultScreen(dpy);
    screen_w = DisplayWidth(dpy, screen);
    screen_h = DisplayHeight(dpy, screen);

    bar_win = XCreateSimpleWindow(dpy, root, 0, screen_h - BAR_HEIGHT, screen_w, BAR_HEIGHT, 0, 0, 0x1A1A1A);
    
    // Подписываем само окно панели на клики
    XSelectInput(dpy, bar_win, ButtonPressMask | ExposureMask);
    
    XMapRaised(dpy, bar_win);
}

void focus_window(Display* dpy, Window client) {
    if (client == None) return;

    Window root_ret, parent_ret, *children_ret;
    unsigned int nchildren_ret;

    // Поднимаем иерархию: ищем фрейм (родителя клиента)
    if (XQueryTree(dpy, client, &root_ret, &parent_ret, &children_ret, &nchildren_ret)) {
        if (children_ret) XFree(children_ret);

        // Если у окна есть родитель, и это не root — значит это наш декоративный фрейм
        if (parent_ret != root_ret && parent_ret != None) {
            XMapRaised(dpy, parent_ret); // Разворачивает фрейм и поднимает его в стеке
        }
    }

    // Показываем само клиентское окно и даем ему фокус
    XMapRaised(dpy, client);
    XSetInputFocus(dpy, client, RevertToParent, CurrentTime);
}

void handle_taskbar_click(Display* dpy, XEvent& ev) {
    // Проверяем, что клик был именно по окну панели
    if (ev.type != ButtonPress || ev.xbutton.window != bar_win) return;

    int click_x = ev.xbutton.x;
    int centerX = screen_w / 2;

    for (int i = 0; i < (int)tasks.size(); ++i) {
        int x = centerX - (TASK_WIDTH / 2) + (i - current_idx) * TASK_WIDTH;
        if (click_x >= x && click_x <= x + TASK_WIDTH) {
            current_idx = i;
            Window win_to_restore = tasks[i].win;

            focus_window(dpy,win_to_restore);
            draw_taskbar(dpy); // Перерисовываем, так как фокус сменился
            break;
        }
    }
}

void add_task(Window win, const char* name) {
    tasks.push_back({win, name ? name : "Unknown"});
}

void remove_task(Window win) {
    tasks.erase(std::remove_if(tasks.begin(), tasks.end(), 
        [win](const AppTask& t) { return t.win == win; }), tasks.end());
    if (current_idx >= (int)tasks.size()) current_idx = 0;
}

void focus_next(Display* dpy) {
    if (tasks.empty()) return;
    current_idx = (current_idx + 1) % tasks.size();
    focus_window(dpy,tasks[current_idx].win);
}

void focus_prev(Display* dpy) {
    if (tasks.empty()) return;
    current_idx = (current_idx - 1 + tasks.size()) % tasks.size();
    focus_window(dpy,tasks[current_idx].win);
}

Window get_current_focus_win() {
    if (tasks.empty()) return None;
    return tasks[current_idx].win;
}

Window get_window_at(int click_x) {
    if (tasks.empty()) return None;
    
    int centerX = screen_w / 2;
    for (int i = 0; i < (int)tasks.size(); ++i) {
        int x = centerX - (TASK_WIDTH / 2) + (i - current_idx) * TASK_WIDTH;
        if (click_x >= x && click_x <= x + TASK_WIDTH) {
            current_idx = i; // Делаем кликнутое окно активным в списке
            return tasks[i].win;
        }
    }
    return None;
}

void draw_taskbar(Display* dpy)
{
    // Очистка панели
    GC gc = DefaultGC(dpy, DefaultScreen(dpy));
    XClearWindow(dpy, bar_win);

    // TODO: рендер часов и индикаторов

    // Скип остального рендера (т.к. там задачи)
    if (tasks.empty()) return;

    int centerX = screen_w / 2;
    
    for (int i = 0; i < (int)tasks.size(); ++i) {
        // Вычисляем позицию относительно фокусного окна
        // Фокусное всегда в центре, остальные смещаются на 200px * разницу индексов
        int offset = (i - current_idx) * TASK_WIDTH;
        int x = centerX - (TASK_WIDTH / 2) + offset;

        // Рисуем прямоугольник задачи
        if (i == current_idx) {
            XSetForeground(dpy, gc, 0x4A90E2); // Синий для фокуса
        } else {
            XSetForeground(dpy, gc, 0x333333); // Серый для остальных
        }

        XFillRectangle(dpy, bar_win, gc, x + 2, 5, TASK_WIDTH - 4, BAR_HEIGHT - 10);
        
        // Рисуем текст (название приложения)
        XSetForeground(dpy, gc, 0xFFFFFF);
        XDrawString(dpy, bar_win, gc, x + 10, BAR_HEIGHT / 2 + 5, tasks[i].name.c_str(), tasks[i].name.length());
    }
    
    XFlush(dpy);
}