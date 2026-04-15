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

    bar_win = XCreateSimpleWindow(dpy, root,
        0, screen_h - BAR_HEIGHT, screen_w, BAR_HEIGHT,
        0, 0, 0x1A1A1A);

    XSelectInput(dpy, bar_win, ButtonPressMask | ExposureMask);
    XMapRaised(dpy, bar_win);
}

static void focus_window(Display* dpy, Window client) {
    if (client == None) return;

    Window root_ret, parent_ret, *children_ret;
    unsigned int nchildren_ret;

    if (XQueryTree(dpy, client, &root_ret, &parent_ret, &children_ret, &nchildren_ret)) {
        if (children_ret) XFree(children_ret);
        if (parent_ret != root_ret && parent_ret != None)
            XMapRaised(dpy, parent_ret);
    }

    XMapRaised(dpy, client);
    XSetInputFocus(dpy, client, RevertToParent, CurrentTime);
}

void handle_taskbar_event(Display* dpy, XEvent& ev) {
    if (ev.xany.window != bar_win) return;

    if (ev.type == Expose && ev.xexpose.count == 0) {
        draw_taskbar(dpy);
        return;
    }

    if (ev.type != ButtonPress) return;

    int click_x = ev.xbutton.x;
    int centerX = screen_w / 2;

    for (int i = 0; i < (int)tasks.size(); ++i) {
        int x = centerX - (TASK_WIDTH / 2) + (i - current_idx) * TASK_WIDTH;
        if (click_x >= x && click_x < x + TASK_WIDTH) {
            current_idx = i;
            focus_window(dpy, tasks[i].win);
            draw_taskbar(dpy);
            break;
        }
    }
}

void add_task(Window win, const char* name) {
    tasks.push_back({win, name ? name : "Unknown"});
}

void remove_task(Window win) {
    tasks.erase(
        std::remove_if(tasks.begin(), tasks.end(),
            [win](const AppTask& t) { return t.win == win; }),
        tasks.end());
    if (current_idx >= (int)tasks.size()) current_idx = 0;
}

void focus_next(Display* dpy) {
    if (tasks.empty()) return;
    current_idx = (current_idx + 1) % (int)tasks.size();
    focus_window(dpy, tasks[current_idx].win);
    draw_taskbar(dpy);
}

void focus_prev(Display* dpy) {
    if (tasks.empty()) return;
    current_idx = (current_idx - 1 + (int)tasks.size()) % (int)tasks.size();
    focus_window(dpy, tasks[current_idx].win);
    draw_taskbar(dpy);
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
        if (click_x >= x && click_x < x + TASK_WIDTH)
            return tasks[i].win;
    }
    return None;
}

void draw_taskbar(Display* dpy)
{
    GC gc = DefaultGC(dpy, DefaultScreen(dpy));
    XClearWindow(dpy, bar_win);

    if (!tasks.empty()) {
        int centerX = screen_w / 2;
        for (int i = 0; i < (int)tasks.size(); ++i) {
            int offset = (i - current_idx) * TASK_WIDTH;
            int x = centerX - (TASK_WIDTH / 2) + offset;

            XSetForeground(dpy, gc, (i == current_idx) ? 0x4A90E2 : 0x333333);
            XFillRectangle(dpy, bar_win, gc, x + 2, 5, TASK_WIDTH - 4, BAR_HEIGHT - 10);

            XSetForeground(dpy, gc, 0xFFFFFF);
            XDrawString(dpy, bar_win, gc,
                x + 10, BAR_HEIGHT / 2 + 5,
                tasks[i].name.c_str(), (int)tasks[i].name.length());
        }
    }

    // Keep the taskbar above all other windows
    XRaiseWindow(dpy, bar_win);
    XFlush(dpy);
}
