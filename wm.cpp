#include "wm.h"
#include "taskbar.h"
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <map>
#include <cstring>
#include <algorithm>
#include <cstdio>

// ─────────────────────────────────────────────
//  X11 error state
// ─────────────────────────────────────────────
bool x_error_occurred = false;

int x_error_handler(Display* dpy, XErrorEvent* ev)
{
    char buf[256];
    XGetErrorText(dpy, ev->error_code, buf, sizeof(buf));
    fprintf(stderr, "[X11 ERROR] opcode=%d  error=%s  id=0x%lx\n",
            ev->request_code, buf, ev->resourceid);
    x_error_occurred = true;
    return 0;
}

// Проверяет, жив ли X-window прямо сейчас.
// XSync сбрасывает буфер — ошибка приходит сразу, а не «где-то потом».
static bool window_alive(Display* dpy, Window win)
{
    if (win == None) return false;
    x_error_occurred = false;
    XWindowAttributes tmp;
    XGetWindowAttributes(dpy, win, &tmp);
    XSync(dpy, False);
    return !x_error_occurred;
}

// ─────────────────────────────────────────────
//  Состояние WM
// ─────────────────────────────────────────────
static std::map<Window, Window> frames;   // frame → client
static Window active_frame = None;
static XButtonEvent start_mouse;
static XWindowAttributes start_attrs;
bool win_pressed = false;

struct WindowGeometry { int x, y, width, height; };
static std::map<Window, WindowGeometry> saved_geometries;
static std::map<Window, bool>           is_maximized;

// Константы кнопок в шапке
static const int BTN_SIZE = 20;
static const int BTN_Y    = 6;

// ─────────────────────────────────────────────
//  Вспомогательные функции
// ─────────────────────────────────────────────

// Возвращает frame по client, или None
static Window frame_of(Window client)
{
    for (auto const& [f, w] : frames)
        if (w == client) return f;
    return None;
}

bool is_ignored_window(Display* dpy, Window win)
{
    // 1. Слишком маленькое — технический виджет
    x_error_occurred = false;
    XWindowAttributes attrs{};
    XGetWindowAttributes(dpy, win, &attrs);
    XSync(dpy, False);
    if (x_error_occurred) return true;
    if (attrs.width < 100 || attrs.height < 100) return true;

    // 2. override_redirect — окно само управляет собой (меню, tooltip)
    if (attrs.override_redirect) return true;

    // 3. EWMH: игнорируем SPLASH, TOOLTIP, NOTIFICATION, DOCK, DESKTOP, MENU, TOOLBAR
    Atom type_atom = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom actual_type; int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char* prop = nullptr;

    if (XGetWindowProperty(dpy, win, type_atom, 0, 1, False, XA_ATOM,
                           &actual_type, &actual_format, &nitems,
                           &bytes_after, &prop) == Success && prop)
    {
        Atom win_type = *(Atom*)prop;
        XFree(prop);

        const char* ignored_types[] = {
            "_NET_WM_WINDOW_TYPE_SPLASH",
            "_NET_WM_WINDOW_TYPE_TOOLTIP",
            "_NET_WM_WINDOW_TYPE_NOTIFICATION",
            "_NET_WM_WINDOW_TYPE_DOCK",
            "_NET_WM_WINDOW_TYPE_DESKTOP",
            "_NET_WM_WINDOW_TYPE_MENU",
            "_NET_WM_WINDOW_TYPE_TOOLBAR",
            "_NET_WM_WINDOW_TYPE_COMBO",
            "_NET_WM_WINDOW_TYPE_DND",
            nullptr
        };
        for (int i = 0; ignored_types[i]; i++) {
            if (win_type == XInternAtom(dpy, ignored_types[i], False))
                return true;
        }
    }

    return false;
}

bool is_main_window(Display* dpy, Window win)
{
    // Диалоги (привязанные к другому окну) — не в таскбар
    Window transient_for = None;
    if (XGetTransientForHint(dpy, win, &transient_for) && transient_for != None)
        return false;

    Atom type_atom = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom actual_type; int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char* prop = nullptr;

    if (XGetWindowProperty(dpy, win, type_atom, 0, 1, False, XA_ATOM,
                           &actual_type, &actual_format, &nitems,
                           &bytes_after, &prop) == Success && prop)
    {
        Atom win_type = *(Atom*)prop;
        XFree(prop);
        Atom normal = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NORMAL", False);
        if (win_type != normal) return false;
    }

    return true;
}

// ─────────────────────────────────────────────
//  Отрисовка шапки фрейма
// ─────────────────────────────────────────────
void draw_frame(Display* dpy, Window frame)
{
    // Фрейм должен быть живым и находиться в нашей таблице
    if (!frames.count(frame)) return;
    if (!window_alive(dpy, frame)) return;

    GC gc = DefaultGC(dpy, DefaultScreen(dpy));

    x_error_occurred = false;
    XWindowAttributes attrs{};
    XGetWindowAttributes(dpy, frame, &attrs);
    XSync(dpy, False);
    if (x_error_occurred) return;

    // Шапка
    XSetForeground(dpy, gc, 0x3C3C3C);
    XFillRectangle(dpy, frame, gc, 0, 0, attrs.width, 32);

    // Синяя рамка при зажатом Win (режим ресайза)
    if (win_pressed) {
        XSetForeground(dpy, gc, 0x4A90E2);
        XFillRectangle(dpy, frame, gc, 0, 32, 4, attrs.height - 32);
        XFillRectangle(dpy, frame, gc, attrs.width - 4, 32, 4, attrs.height - 32);
        XFillRectangle(dpy, frame, gc, 0, attrs.height - 4, attrs.width, 4);
    }

    // Кнопки (macOS-порядок: закрыть, развернуть, свернуть)
    XSetForeground(dpy, gc, 0xFF5F56); // Close  — красный
    XFillRectangle(dpy, frame, gc, attrs.width - 26, BTN_Y, BTN_SIZE, BTN_SIZE);
    XSetForeground(dpy, gc, 0x27C93F); // Maximize — зелёный
    XFillRectangle(dpy, frame, gc, attrs.width - 52, BTN_Y, BTN_SIZE, BTN_SIZE);
    XSetForeground(dpy, gc, 0xFFBD2E); // Minimize — жёлтый
    XFillRectangle(dpy, frame, gc, attrs.width - 78, BTN_Y, BTN_SIZE, BTN_SIZE);

    // Заголовок окна
    Window client = frames[frame];
    if (window_alive(dpy, client)) {
        char* name = nullptr;
        x_error_occurred = false;
        XFetchName(dpy, client, &name);
        XSync(dpy, False);
        if (!x_error_occurred && name) {
            XSetForeground(dpy, gc, 0xFFFFFF);
            XDrawString(dpy, frame, gc, 10, 20, name, (int)strlen(name));
            XFree(name);
        }
    }
}

// ─────────────────────────────────────────────
//  Добавление рамки вокруг нового окна
// ─────────────────────────────────────────────
void frame_window(Display* dpy, Window win)
{
    if (win == None) return;

    // Окно должно быть живым
    if (!window_alive(dpy, win)) return;

    // Получаем атрибуты
    x_error_occurred = false;
    XWindowAttributes attrs{};
    XGetWindowAttributes(dpy, win, &attrs);
    XSync(dpy, False);
    if (x_error_occurred) return;

    // override_redirect — окно само себя декорирует
    if (attrs.override_redirect) {
        XMapWindow(dpy, win);
        return;
    }

    // Splash, tooltip и прочий мусор — показываем как есть
    if (is_ignored_window(dpy, win)) {
        XMapWindow(dpy, win);
        return;
    }

    // Защита от двойного фреймирования
    if (frame_of(win) != None) return;

    // Разумные минимальные размеры
    int cw = (attrs.width  > 10) ? attrs.width  : 600;
    int ch = (attrs.height > 10) ? attrs.height : 400;

    // Создаём контейнер-фрейм
    x_error_occurred = false;
    Window frame = XCreateSimpleWindow(
        dpy, DefaultRootWindow(dpy),
        attrs.x, attrs.y,
        cw + 8, ch + 40,
        0, 0, 0x2E2E2E
    );
    XSync(dpy, False);
    if (x_error_occurred || frame == None) return;

    saved_geometries[frame] = {attrs.x, attrs.y, cw + 8, ch + 40};
    is_maximized[frame] = false;

    XSelectInput(dpy, frame,
        SubstructureRedirectMask | SubstructureNotifyMask |
        ExposureMask | ButtonPressMask | ButtonReleaseMask |
        PointerMotionMask);

    // Позиционируем клиентское окно внутри фрейма
    x_error_occurred = false;
    XMoveResizeWindow(dpy, win, 4, 32, cw, ch);
    XSync(dpy, False);
    if (x_error_occurred) {
        XDestroyWindow(dpy, frame);
        return;
    }

    // Репарентинг — самое опасное место
    x_error_occurred = false;
    XReparentWindow(dpy, win, frame, 4, 32);
    XSync(dpy, False);
    if (x_error_occurred) {
        XDestroyWindow(dpy, frame);
        return;
    }

    // Show and focus
    XMapWindow(dpy, frame);
    XMapWindow(dpy, win);
    XSetInputFocus(dpy, win, RevertToPointerRoot, CurrentTime);

    frames[frame] = win;

    // Добавляем в таскбар только «настоящие» главные окна
    if (is_main_window(dpy, win)) {
        char* name = nullptr;
        x_error_occurred = false;
        XFetchName(dpy, win, &name);
        XSync(dpy, False);
        if (!x_error_occurred && name) {
            add_task(win, name);
            XFree(name);
        } else {
            add_task(win, "Unknown App");
        }
        draw_taskbar(dpy);
    }
}

// ─────────────────────────────────────────────
//  Maximize / Minimize
// ─────────────────────────────────────────────
void maximize_window(Display* dpy, Window client)
{
    Window frame = frame_of(client);
    if (frame == None) return;
    if (!window_alive(dpy, frame)) return;

    int sw = DisplayWidth(dpy,  DefaultScreen(dpy));
    int sh = DisplayHeight(dpy, DefaultScreen(dpy));
    const int BAR_H = 40; // высота таскбара

    if (!is_maximized[frame]) {
        x_error_occurred = false;
        XWindowAttributes attrs{};
        XGetWindowAttributes(dpy, frame, &attrs);
        XSync(dpy, False);
        if (x_error_occurred) return;

        saved_geometries[frame] = {attrs.x, attrs.y, attrs.width, attrs.height};
        XMoveResizeWindow(dpy, frame,  0, 0, sw, sh - BAR_H);
        XMoveResizeWindow(dpy, client, 4, 32, sw - 8, sh - BAR_H - 36);
        is_maximized[frame] = true;
    } else {
        WindowGeometry g = saved_geometries[frame];
        XMoveResizeWindow(dpy, frame,  g.x, g.y, g.width, g.height);
        XMoveResizeWindow(dpy, client, 4, 32, g.width - 8, g.height - 40);
        is_maximized[frame] = false;
    }
}

void minimize_window(Display* dpy, Window client)
{
    Window frame = frame_of(client);
    if (frame == None) return;
    XUnmapWindow(dpy, frame);
    // XUnmapWindow на клиента не нужен — он дочерний, скроется вместе с фреймом
}

// ─────────────────────────────────────────────
//  Главный обработчик событий
// ─────────────────────────────────────────────
void handle_wm_events(Display* dpy, XEvent& ev)
{
    // Обновляем состояние клавиши Win
    {
        Window rr, cr; int rx, ry, wx, wy; unsigned int mask;
        if (XQueryPointer(dpy, DefaultRootWindow(dpy),
                          &rr, &cr, &rx, &ry, &wx, &wy, &mask))
            win_pressed = (mask & Mod4Mask);
    }

    // ── MapRequest ──────────────────────────────
    if (ev.type == MapRequest)
    {
        frame_window(dpy, ev.xmaprequest.window);
    }

    // ── Expose ──────────────────────────────────
    else if (ev.type == Expose && ev.xexpose.count == 0)
    {
        if (frames.count(ev.xexpose.window))
            draw_frame(dpy, ev.xexpose.window);
    }

    // ── ButtonPress ─────────────────────────────
    else if (ev.type == ButtonPress && frames.count(ev.xbutton.window))
    {
        Window frame  = ev.xbutton.window;
        Window client = frames[frame];

        if (!window_alive(dpy, frame)) return;

        x_error_occurred = false;
        XWindowAttributes attrs{};
        XGetWindowAttributes(dpy, frame, &attrs);
        XSync(dpy, False);
        if (x_error_occurred) return;

        int cx = ev.xbutton.x;
        int cy = ev.xbutton.y;

        if (cy >= BTN_Y && cy <= BTN_Y + BTN_SIZE)
        {
            // ── Закрыть ──
            if (cx >= attrs.width - 26 && cx <= attrs.width - 6)
            {
                if (!window_alive(dpy, client)) return;

                Atom wm_protocols     = XInternAtom(dpy, "WM_PROTOCOLS",      False);
                Atom wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW",  False);

                Atom* protocols = nullptr; int n = 0;
                bool supports_delete = false;
                if (XGetWMProtocols(dpy, client, &protocols, &n)) {
                    for (int i = 0; i < n; i++)
                        if (protocols[i] == wm_delete_window) supports_delete = true;
                    XFree(protocols);
                }

                if (supports_delete) {
                    XEvent msg{};
                    msg.xclient.type         = ClientMessage;
                    msg.xclient.message_type = wm_protocols;
                    msg.xclient.window       = client;
                    msg.xclient.format       = 32;
                    msg.xclient.data.l[0]    = wm_delete_window;
                    msg.xclient.data.l[1]    = CurrentTime;
                    XSendEvent(dpy, client, False, NoEventMask, &msg);
                } else {
                    XKillClient(dpy, client);
                }
                draw_taskbar(dpy);
                return;
            }

            // ── Развернуть ──
            if (cx >= attrs.width - 52 && cx <= attrs.width - 32) {
                maximize_window(dpy, client);
                return;
            }

            // ── Свернуть ──
            if (cx >= attrs.width - 78 && cx <= attrs.width - 58) {
                minimize_window(dpy, client);
                return;
            }
        }

        // Начало перетаскивания / ресайза
        active_frame = frame;
        x_error_occurred = false;
        XGetWindowAttributes(dpy, active_frame, &start_attrs);
        XSync(dpy, False);
        if (x_error_occurred) { active_frame = None; return; }
        start_mouse = ev.xbutton;
        XRaiseWindow(dpy, active_frame);
    }

    // ── MotionNotify ────────────────────────────
    else if (ev.type == MotionNotify && active_frame != None)
    {
        if (!window_alive(dpy, active_frame)) { active_frame = None; return; }

        int dx = ev.xmotion.x_root - start_mouse.x_root;
        int dy = ev.xmotion.y_root - start_mouse.y_root;

        if (win_pressed) {
            // Ресайз
            int nw = std::max(120, start_attrs.width  + dx);
            int nh = std::max( 60, start_attrs.height + dy);
            XMoveResizeWindow(dpy, active_frame, start_attrs.x, start_attrs.y, nw, nh);
            if (frames.count(active_frame))
                XMoveResizeWindow(dpy, frames[active_frame], 4, 32, nw - 8, nh - 40);
        } else {
            // Перемещение
            XMoveWindow(dpy, active_frame, start_attrs.x + dx, start_attrs.y + dy);
        }
    }

    // ── ButtonRelease ───────────────────────────
    else if (ev.type == ButtonRelease)
    {
        active_frame = None;
    }

    // ── UnmapNotify ─────────────────────────────
    else if (ev.type == UnmapNotify)
    {
        Window w = ev.xunmap.window;

        // Ищем: может это сам фрейм
        auto it = frames.find(w);

        // Или это клиентское окно внутри фрейма
        if (it == frames.end()) {
            for (auto fit = frames.begin(); fit != frames.end(); ++fit) {
                if (fit->second == w) { it = fit; break; }
            }
        }

        if (it == frames.end()) return; // не наше — игнорируем

        // Прячем фрейм (клиент уже спрятан сервером)
        XUnmapWindow(dpy, it->first);
    }

    // ── DestroyNotify ───────────────────────────
    else if (ev.type == DestroyNotify)
    {
        Window w = ev.xdestroywindow.window;

        // Уничтожен сам фрейм?
        auto it = frames.find(w);
        if (it != frames.end()) {

            remove_task(it->second);
            draw_taskbar(dpy);
            
            saved_geometries.erase(it->first);
            is_maximized.erase(it->first);
            frames.erase(it);
            if (active_frame == w) active_frame = None;
            return;
        }

        // Уничтожено клиентское окно?
        for (auto fit = frames.begin(); fit != frames.end(); ++fit) {
            if (fit->second == w) {
                Window frame = fit->first;

                remove_task(w);
                draw_taskbar(dpy);
                
                // Уничтожаем фрейм — НЕ обращаемся к уже мёртвому клиенту
                XDestroyWindow(dpy, frame);

                saved_geometries.erase(frame);
                is_maximized.erase(frame);
                if (active_frame == frame) active_frame = None;
                frames.erase(fit);
                break;
            }
        }
    }

    // ── ConfigureRequest ────────────────────────
    // Клиент просит поменять размер/позицию — уважаем, но адаптируем под фрейм
    else if (ev.type == ConfigureRequest)
    {
        XConfigureRequestEvent& cr = ev.xconfigurerequest;
        Window frame = frame_of(cr.window);

        if (frame != None && window_alive(dpy, frame)) {
            if (cr.value_mask & (CWWidth | CWHeight)) {
                x_error_occurred = false;
                XWindowAttributes fa{};
                XGetWindowAttributes(dpy, frame, &fa);
                XSync(dpy, False);
                if (!x_error_occurred) {
                    int nw = (cr.value_mask & CWWidth)  ? cr.width  + 8  : fa.width;
                    int nh = (cr.value_mask & CWHeight) ? cr.height + 40 : fa.height;
                    XResizeWindow(dpy, frame, nw, nh);
                }
            }
        }

        // В любом случае передаём запрос дальше (иначе клиент зависнет)
        XWindowChanges wc{};
        wc.x            = cr.x;
        wc.y            = cr.y;
        wc.width        = cr.width;
        wc.height       = cr.height;
        wc.border_width = cr.border_width;
        wc.sibling      = cr.above;
        wc.stack_mode   = cr.detail;
        XConfigureWindow(dpy, cr.window, cr.value_mask, &wc);
    }
}