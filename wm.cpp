#include "wm.h"
#include "taskbar.h"
#include <X11/Xutil.h>
#include <map>
#include <cstring>
#include <algorithm>

static std::map<Window, Window> frames;
static Window active_frame = None;
static XButtonEvent start_mouse;
static XWindowAttributes start_attrs;
bool win_pressed = false;

struct WindowGeometry {
    int x, y, width, height;
};

static std::map<Window, WindowGeometry> saved_geometries;
static std::map<Window, bool> is_maximized;

// Константы кнопок
const int BTN_SIZE = 20;
const int BTN_GAP = 6;
const int BTN_Y = 6;

void frame_window(Display* dpy, Window win) {
    XWindowAttributes attrs;
    XGetWindowAttributes(dpy, win, &attrs);

    if (attrs.override_redirect || win == None) return;

    // Устанавливаем минимально разумные размеры, если приложение тупит
    int w = (attrs.width > 10) ? attrs.width : 600;
    int h = (attrs.height > 10) ? attrs.height : 400;

    // Создаем окно
    Window frame = XCreateSimpleWindow(
        dpy, DefaultRootWindow(dpy),
        attrs.x, attrs.y, w + 8, h + 40,
        0, 0, 0x2E2E2E
    );

    // Сохраняем геометрию фрейма, чтобы кнопке Maximize было куда откатываться
    saved_geometries[frame] = {attrs.x, attrs.y, w + 8, h + 40};
    is_maximized[frame] = false;

    XSelectInput(dpy, frame, SubstructureRedirectMask | SubstructureNotifyMask | 
                             ExposureMask | ButtonPressMask | ButtonReleaseMask | 
                             PointerMotionMask);

    // Перемещаем и ресайзим само клиентское окно ПЕРЕД репарентингом
    XMoveResizeWindow(dpy, win, 4, 32, w, h);
    
    // Репарентинг
    XReparentWindow(dpy, win, frame, 4, 32);
    XMapWindow(dpy, frame);
    XMapWindow(dpy, win);

    frames[frame] = win;

    char* name;
    if (XFetchName(dpy, win, &name)) {
        add_task(win, name);
        XFree(name);
    } else {
        add_task(win, "Unknown App");
    }
}

void draw_frame(Display* dpy, Window frame) {
    GC gc = DefaultGC(dpy, DefaultScreen(dpy));
    XWindowAttributes attrs;
    XGetWindowAttributes(dpy, frame, &attrs);

    // Заголовок (шапка)
    XSetForeground(dpy, gc, 0x3C3C3C); 
    XFillRectangle(dpy, frame, gc, 0, 0, attrs.width, 32);

    // Инсет-рамка при зажатом Win
    if (win_pressed) {
        XSetForeground(dpy, gc, 0x4A90E2);
        XFillRectangle(dpy, frame, gc, 0, 32, 4, attrs.height - 32);
        XFillRectangle(dpy, frame, gc, attrs.width - 4, 32, 4, attrs.height - 32);
        XFillRectangle(dpy, frame, gc, 0, attrs.height - 4, attrs.width, 4);
    }

    // Кнопки справа
    // Close (Red)
    XSetForeground(dpy, gc, 0xFF5F56);
    XFillRectangle(dpy, frame, gc, attrs.width - 26, BTN_Y, BTN_SIZE, BTN_SIZE);
    // Maximize (Green)
    XSetForeground(dpy, gc, 0x27C93F);
    XFillRectangle(dpy, frame, gc, attrs.width - 52, BTN_Y, BTN_SIZE, BTN_SIZE);
    // Minimize (Yellow)
    XSetForeground(dpy, gc, 0xFFBD2E);
    XFillRectangle(dpy, frame, gc, attrs.width - 78, BTN_Y, BTN_SIZE, BTN_SIZE);
    
    // Текст заголовка
    XSetForeground(dpy, gc, 0xFFFFFF);
    char* name;
    if (XFetchName(dpy, frames[frame], &name)) {
        XDrawString(dpy, frame, gc, 10, 20, name, strlen(name));
        XFree(name);
    }
}

void handle_wm_events(Display* dpy, XEvent& ev) {
    Window root_ret, child_ret;
    int root_x, root_y, win_x, win_y;
    unsigned int mask;
    XQueryPointer(dpy, DefaultRootWindow(dpy), &root_ret, &child_ret, &root_x, &root_y, &win_x, &win_y, &mask);
    win_pressed = (mask & Mod4Mask);

    if (ev.type == MapRequest) {
        frame_window(dpy, ev.xmaprequest.window);
    } 
    else if (ev.type == Expose) {
        if (frames.count(ev.xexpose.window)) draw_frame(dpy, ev.xexpose.window);
    }
    else if (ev.type == ButtonPress && frames.count(ev.xbutton.window)) {
        Window frame = ev.xbutton.window;
        Window client = frames[frame];
        XWindowAttributes attrs;
        XGetWindowAttributes(dpy, frame, &attrs);

        int click_x = ev.xbutton.x;
        int click_y = ev.xbutton.y;

        // Проверка кликов по кнопкам (Y у всех один и тот же)
        if (click_y >= BTN_Y && click_y <= BTN_Y + BTN_SIZE) {
            // Close
            if (click_x >= (int)attrs.width - 26 && click_x <= (int)attrs.width - 6)
            {
                Atom wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
                Atom wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW", False);

                // Проверяем, поддерживает ли приложение вежливое закрытие
                Atom* protocols;
                int n;
                bool supports_delete = false;
                if (XGetWMProtocols(dpy, client, &protocols, &n)) {
                    for (int i = 0; i < n; i++) {
                        if (protocols[i] == wm_delete_window) supports_delete = true;
                    }
                    XFree(protocols);
                }

                if (supports_delete) {
                    // Отправляем клиентское сообщение "Закройся, пожалуйста"
                    XEvent msg;
                    msg.xclient.type = ClientMessage;
                    msg.xclient.message_type = wm_protocols;
                    msg.xclient.window = client;
                    msg.xclient.format = 32;
                    msg.xclient.data.l[0] = wm_delete_window;
                    msg.xclient.data.l[1] = CurrentTime;
                    XSendEvent(dpy, client, False, 0, &msg);
                } else {
                    // Если приложение старое/тупое и не понимает протоколов — убиваем жестко
                    XKillClient(dpy, client);
                }

                // Убираем окно из нашей базы статусов окна
                saved_geometries.erase(frame);
                is_maximized.erase(frame);

                return;
            }
            // Maximize
            if (click_x >= (int)attrs.width - 52 && click_x <= (int)attrs.width - 32) {
                maximize_window(dpy, client);
                return;
            }
            // Minimize
            if (click_x >= (int)attrs.width - 78 && click_x <= (int)attrs.width - 58) {
                minimize_window(dpy, client);
                return;
            }
        }

        active_frame = frame;
        XGetWindowAttributes(dpy, active_frame, &start_attrs);
        start_mouse = ev.xbutton;
        XRaiseWindow(dpy, active_frame);
    }
    else if (ev.type == MotionNotify && active_frame != None) {
        int dx = ev.xmotion.x_root - start_mouse.x_root;
        int dy = ev.xmotion.y_root - start_mouse.y_root;

        if (win_pressed) {
            int new_w = std::max(120, start_attrs.width + dx);
            int new_h = std::max(60, start_attrs.height + dy);
            XMoveResizeWindow(dpy, active_frame, start_attrs.x, start_attrs.y, new_w, new_h);
            XMoveResizeWindow(dpy, frames[active_frame], 4, 32, new_w - 8, new_h - 40);
        } else {
            XMoveWindow(dpy, active_frame, start_attrs.x + dx, start_attrs.y + dy);
        }
    }
    else if (ev.type == ButtonRelease) {
        active_frame = None;
    }
    else if (ev.type == UnmapNotify || ev.type == DestroyNotify) {
        // Нам нужно найти, чье это окно. 
        // Важно: событие может прийти как для фрейма, так и для клиента.
        for (auto it = frames.begin(); it != frames.end(); ) {
            Window frame = it->first;
            Window client = it->second;

            if (client == ev.xany.window || frame == ev.xany.window) {
                // 1. Убираем из таскбара
                remove_task(client);
                
                // 2. Если уничтожен клиент, нам БОЛЬШЕ НЕ НУЖЕН фрейм. Уничтожаем его.
                // Используем XDestroyWindow только для фрейма.
                if (ev.type == DestroyNotify && ev.xdestroywindow.window == client) {
                    XDestroyWindow(dpy, frame);
                } else if (ev.type == UnmapNotify && ev.xunmap.window == client) {
                    // Если окно просто анмапнулось (скрылось), скрываем и фрейм
                    XUnmapWindow(dpy, frame);
                }

                // 3. Стираем из мапы и выходим из цикла
                it = frames.erase(it);
                break; 
            } else {
                ++it;
            }
        }
    }
}

void maximize_window(Display* dpy, Window client) {
    int sw = DisplayWidth(dpy, DefaultScreen(dpy));
    int sh = DisplayHeight(dpy, DefaultScreen(dpy));
    const int BAR_H = 40;

    for (auto const& [frame, win] : frames) {
        if (win == client) {
            if (!is_maximized[frame]) {
                // СОХРАНЯЕМ текущие размеры перед максимизацией
                XWindowAttributes attrs;
                XGetWindowAttributes(dpy, frame, &attrs);
                saved_geometries[frame] = {attrs.x, attrs.y, attrs.width, attrs.height};

                // МАКСИМИЗИРУЕМ
                XMoveResizeWindow(dpy, frame, 0, 0, sw, sh - BAR_H);
                // Внутреннее окно: -8px по ширине (рамки), -40px по высоте (шапка + нижний бортик)
                XMoveResizeWindow(dpy, win, 4, 32, sw - 8, sh - BAR_H - 36);
                
                is_maximized[frame] = true;
            } else {
                // ВОССТАНАВЛИВАЕМ из сохраненных данных
                WindowGeometry geom = saved_geometries[frame];
                XMoveResizeWindow(dpy, frame, geom.x, geom.y, geom.width, geom.height);
                XMoveResizeWindow(dpy, win, 4, 32, geom.width - 8, geom.height - 40);
                
                is_maximized[frame] = false;
            }
            
            XMapRaised(dpy, frame);
            XMapRaised(dpy, win);
            break;
        }
    }
}

void minimize_window(Display* dpy, Window client) {
    // Просто прячем клиентское окно. Фрейм тоже можно спрятать.
    for (auto const& [frame, win] : frames) {
        if (win == client) {
            XUnmapWindow(dpy, frame);
            break;
        }
    }
}