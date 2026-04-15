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
//  WM state
// ─────────────────────────────────────────────
static std::map<Window, Window> frames;       // frame → client
static Window             active_frame = None;
static XButtonEvent       start_mouse;
static XWindowAttributes  start_attrs;
bool win_pressed = false;

struct WindowGeometry { int x, y, width, height; };
static std::map<Window, WindowGeometry> saved_geometries;
static std::map<Window, bool>           is_maximized;

static const int BTN_SIZE = 20;
static const int BTN_Y    = 6;
static const int BAR_H    = 40;

static Window frame_of(Window client)
{
    for (auto const& [f, w] : frames)
        if (w == client) return f;
    return None;
}

// ─────────────────────────────────────────────
//  Tiling overlay
// ─────────────────────────────────────────────

static Window   tile_overlay = None;
static TileZone current_zone = ZONE_NONE;
static Pixmap   tile_stipple = None;

struct TileRect { int x, y, w, h; };

static TileRect zone_rect(TileZone z, int sw, int sh)
{
    int uh = sh - BAR_H;
    int hw = sw / 2, hh = uh / 2;
    switch (z) {
        case ZONE_LEFT:  return {0,  0,  hw,      uh     };
        case ZONE_RIGHT: return {hw, 0,  sw - hw, uh     };
        case ZONE_TOP:   return {0,  0,  sw,      hh     };
        case ZONE_TL:    return {0,  0,  hw,      hh     };
        case ZONE_TR:    return {hw, 0,  sw - hw, hh     };
        case ZONE_BL:    return {0,  hh, hw,      uh - hh};
        case ZONE_BR:    return {hw, hh, sw - hw, uh - hh};
        default:         return {0,  0,  0,       0      };
    }
}

// Detect which tiling zone the cursor is in.
// Corners (120 px from each corner) = quarter-tile.
// Edges (16 px from each border) = half-tile.
// Corners take priority over edges.
static TileZone detect_zone(int mx, int my, int sw, int sh)
{
    const int CORNER = 120;
    const int EDGE   = 16;
    int uh = sh - BAR_H;

    if (my >= uh) return ZONE_NONE;   // over taskbar

    bool cl = mx < CORNER,     cr = mx >= sw - CORNER;
    bool ct = my < CORNER,     cb = my >= uh - CORNER;

    if (cl && ct) return ZONE_TL;
    if (cr && ct) return ZONE_TR;
    if (cl && cb) return ZONE_BL;
    if (cr && cb) return ZONE_BR;

    if (mx < EDGE)       return ZONE_LEFT;
    if (mx >= sw - EDGE) return ZONE_RIGHT;
    if (my < EDGE)       return ZONE_TOP;

    return ZONE_NONE;
}

// Forward declaration (defined after frame helpers)
void draw_frame(Display* dpy, Window frame);

void init_wm_overlay(Display* dpy)
{
    // 8×2 checkerboard — every other pixel gives a stipple "transparency" look
    static const char data[] = { '\xAA', '\x55' };
    tile_stipple = XCreateBitmapFromData(
        dpy, DefaultRootWindow(dpy), data, 8, 2);
}

static void repaint_overlay(Display* dpy, int w, int h)
{
    if (tile_overlay == None) return;
    GC gc = DefaultGC(dpy, DefaultScreen(dpy));
    if (tile_stipple != None) {
        XSetStipple(dpy, gc, tile_stipple);
        XSetFillStyle(dpy, gc, FillOpaqueStippled);
    }
    XSetForeground(dpy, gc, 0x4A90E2);   // bright blue (stipple foreground)
    XSetBackground(dpy, gc, 0x1A3A5A);   // dark teal  (stipple background)
    XFillRectangle(dpy, tile_overlay, gc, 0, 0, w, h);
    if (tile_stipple != None)
        XSetFillStyle(dpy, gc, FillSolid);
    XFlush(dpy);
}

static void show_tile_overlay(Display* dpy, TileRect r)
{
    if (tile_overlay == None) {
        XSetWindowAttributes wa{};
        wa.override_redirect = True;
        wa.background_pixel  = 0x1A3A5A;
        tile_overlay = XCreateWindow(
            dpy, DefaultRootWindow(dpy),
            r.x, r.y, r.w, r.h, 0,
            CopyFromParent, InputOutput, CopyFromParent,
            CWOverrideRedirect | CWBackPixel, &wa);
        XSelectInput(dpy, tile_overlay, ExposureMask);
    } else {
        XMoveResizeWindow(dpy, tile_overlay, r.x, r.y, r.w, r.h);
    }
    XMapRaised(dpy, tile_overlay);
    repaint_overlay(dpy, r.w, r.h);
}

static void hide_tile_overlay(Display* dpy)
{
    if (tile_overlay != None)
        XUnmapWindow(dpy, tile_overlay);
    current_zone = ZONE_NONE;
}

static void apply_tile(Display* dpy, Window frame, TileZone zone)
{
    if (zone == ZONE_NONE || !frames.count(frame)) return;
    if (!window_alive(dpy, frame)) return;
    Window client = frames[frame];

    int sw = DisplayWidth(dpy,  DefaultScreen(dpy));
    int sh = DisplayHeight(dpy, DefaultScreen(dpy));
    TileRect r = zone_rect(zone, sw, sh);

    // Save pre-tile geometry so Win+Up / drag can restore it
    x_error_occurred = false;
    XWindowAttributes fa{};
    XGetWindowAttributes(dpy, frame, &fa);
    XSync(dpy, False);
    if (!x_error_occurred)
        saved_geometries[frame] = {fa.x, fa.y, fa.width, fa.height};
    is_maximized[frame] = false;

    XMoveResizeWindow(dpy, frame,  r.x, r.y, r.w,      r.h);
    XMoveResizeWindow(dpy, client, 4,   32,  r.w - 8,  r.h - 40);
    draw_frame(dpy, frame);
}

// ─────────────────────────────────────────────
//  Window classification
// ─────────────────────────────────────────────
bool is_ignored_window(Display* dpy, Window win)
{
    x_error_occurred = false;
    XWindowAttributes attrs{};
    XGetWindowAttributes(dpy, win, &attrs);
    XSync(dpy, False);
    if (x_error_occurred) return true;
    if (attrs.width < 100 || attrs.height < 100) return true;
    if (attrs.override_redirect) return true;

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
        for (int i = 0; ignored_types[i]; i++)
            if (win_type == XInternAtom(dpy, ignored_types[i], False))
                return true;
    }
    return false;
}

bool is_main_window(Display* dpy, Window win)
{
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
        if (win_type != XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NORMAL", False))
            return false;
    }
    return true;
}

// ─────────────────────────────────────────────
//  Frame titlebar drawing
// ─────────────────────────────────────────────
void draw_frame(Display* dpy, Window frame)
{
    if (!frames.count(frame)) return;
    if (!window_alive(dpy, frame)) return;

    GC gc = DefaultGC(dpy, DefaultScreen(dpy));

    x_error_occurred = false;
    XWindowAttributes attrs{};
    XGetWindowAttributes(dpy, frame, &attrs);
    XSync(dpy, False);
    if (x_error_occurred) return;

    XSetForeground(dpy, gc, 0x3C3C3C);
    XFillRectangle(dpy, frame, gc, 0, 0, attrs.width, 32);

    if (win_pressed) {
        XSetForeground(dpy, gc, 0x4A90E2);
        XFillRectangle(dpy, frame, gc, 0, 32, 4, attrs.height - 32);
        XFillRectangle(dpy, frame, gc, attrs.width - 4, 32, 4, attrs.height - 32);
        XFillRectangle(dpy, frame, gc, 0, attrs.height - 4, attrs.width, 4);
    }

    // Buttons: close (red), maximize (green), minimize (yellow)
    XSetForeground(dpy, gc, 0xFF5F56);
    XFillRectangle(dpy, frame, gc, attrs.width - 26, BTN_Y, BTN_SIZE, BTN_SIZE);
    XSetForeground(dpy, gc, 0x27C93F);
    XFillRectangle(dpy, frame, gc, attrs.width - 52, BTN_Y, BTN_SIZE, BTN_SIZE);
    XSetForeground(dpy, gc, 0xFFBD2E);
    XFillRectangle(dpy, frame, gc, attrs.width - 78, BTN_Y, BTN_SIZE, BTN_SIZE);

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
//  Frame a new window
// ─────────────────────────────────────────────
void frame_window(Display* dpy, Window win)
{
    if (win == None) return;
    if (!window_alive(dpy, win)) return;

    x_error_occurred = false;
    XWindowAttributes attrs{};
    XGetWindowAttributes(dpy, win, &attrs);
    XSync(dpy, False);
    if (x_error_occurred) return;

    if (attrs.override_redirect) { XMapWindow(dpy, win); return; }
    if (is_ignored_window(dpy, win)) { XMapWindow(dpy, win); return; }
    if (frame_of(win) != None) return;   // already framed

    int sw = DisplayWidth(dpy,  DefaultScreen(dpy));
    int sh = DisplayHeight(dpy, DefaultScreen(dpy));

    // Minimum sensible size
    int cw = (attrs.width  > 10) ? attrs.width  : 600;
    int ch = (attrs.height > 10) ? attrs.height : 400;

    // Cap oversized windows to the usable display area.
    // Windows larger than the screen (e.g. GIMP on a small virtual display)
    // will be clamped and then auto-maximized below.
    const int max_cw = sw - 8;
    const int max_ch = sh - BAR_H - 40;
    bool oversized   = (cw > max_cw) || (ch > max_ch);
    if (cw > max_cw) cw = max_cw;
    if (ch > max_ch) ch = max_ch;

    x_error_occurred = false;
    Window frame = XCreateSimpleWindow(
        dpy, DefaultRootWindow(dpy),
        attrs.x, attrs.y,
        cw + 8, ch + 40,
        0, 0, 0x2E2E2E);
    XSync(dpy, False);
    if (x_error_occurred || frame == None) return;

    saved_geometries[frame] = {attrs.x, attrs.y, cw + 8, ch + 40};
    is_maximized[frame] = false;

    XSelectInput(dpy, frame,
        SubstructureRedirectMask | SubstructureNotifyMask |
        ExposureMask | ButtonPressMask | ButtonReleaseMask |
        PointerMotionMask);

    // Resize client to match capped dimensions — do NOT pre-move it in root
    // coordinates (that caused a visual flash and potential content misalignment).
    x_error_occurred = false;
    XResizeWindow(dpy, win, cw, ch);
    XSync(dpy, False);
    if (x_error_occurred) { XDestroyWindow(dpy, frame); return; }

    x_error_occurred = false;
    XReparentWindow(dpy, win, frame, 4, 32);
    XSync(dpy, False);
    if (x_error_occurred) { XDestroyWindow(dpy, frame); return; }

    // ICCCM §4.1.5 — synthetic ConfigureNotify so the client knows its
    // root-relative position.  Without this, apps that place sub-windows
    // (tooltips, menus, popups) relative to their own origin will offset
    // them incorrectly, which appears as "shifted content".
    {
        XEvent cfg{};
        cfg.xconfigure.type              = ConfigureNotify;
        cfg.xconfigure.send_event        = True;
        cfg.xconfigure.display           = dpy;
        cfg.xconfigure.event             = win;
        cfg.xconfigure.window            = win;
        cfg.xconfigure.x                 = attrs.x + 4;    // root-relative
        cfg.xconfigure.y                 = attrs.y + 32;
        cfg.xconfigure.width             = cw;
        cfg.xconfigure.height            = ch;
        cfg.xconfigure.border_width      = 0;
        cfg.xconfigure.above             = None;
        cfg.xconfigure.override_redirect = False;
        XSendEvent(dpy, win, False, StructureNotifyMask, &cfg);
    }

    XMapWindow(dpy, frame);
    XMapWindow(dpy, win);
    XSetInputFocus(dpy, win, RevertToPointerRoot, CurrentTime);

    frames[frame] = win;

    // Auto-maximize oversized windows; give them a sane restore size so
    // Win+Up brings them back to something reasonable rather than the
    // original oversized dimensions.
    if (oversized) {
        maximize_window(dpy, win);
        saved_geometries[frame] = {
            (sw - 800) / 2,
            (sh - 640) / 2,
            808, 640
        };
    }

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
}

// ─────────────────────────────────────────────
//  Main event handler
// ─────────────────────────────────────────────
void handle_wm_events(Display* dpy, XEvent& ev)
{
    {
        Window rr, cr; int rx, ry, wx, wy; unsigned int mask;
        if (XQueryPointer(dpy, DefaultRootWindow(dpy),
                          &rr, &cr, &rx, &ry, &wx, &wy, &mask))
            win_pressed = (mask & Mod4Mask);
    }

    // ── MapRequest ──────────────────────────────────────────────────────────
    if (ev.type == MapRequest)
    {
        frame_window(dpy, ev.xmaprequest.window);
    }

    // ── Expose ──────────────────────────────────────────────────────────────
    else if (ev.type == Expose && ev.xexpose.count == 0)
    {
        if (tile_overlay != None && ev.xexpose.window == tile_overlay) {
            x_error_occurred = false;
            XWindowAttributes oa{};
            XGetWindowAttributes(dpy, tile_overlay, &oa);
            XSync(dpy, False);
            if (!x_error_occurred)
                repaint_overlay(dpy, oa.width, oa.height);
        } else if (frames.count(ev.xexpose.window)) {
            draw_frame(dpy, ev.xexpose.window);
        }
    }

    // ── ButtonPress ─────────────────────────────────────────────────────────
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
            // Close
            if (cx >= attrs.width - 26 && cx <= attrs.width - 6)
            {
                if (!window_alive(dpy, client)) return;
                Atom wm_protocols     = XInternAtom(dpy, "WM_PROTOCOLS",     False);
                Atom wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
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

            // Maximize
            if (cx >= attrs.width - 52 && cx <= attrs.width - 32) {
                maximize_window(dpy, client);
                return;
            }

            // Minimize
            if (cx >= attrs.width - 78 && cx <= attrs.width - 58) {
                minimize_window(dpy, client);
                return;
            }
        }

        // Start drag / resize
        active_frame = frame;
        x_error_occurred = false;
        XGetWindowAttributes(dpy, active_frame, &start_attrs);
        XSync(dpy, False);
        if (x_error_occurred) { active_frame = None; return; }
        start_mouse = ev.xbutton;
        XRaiseWindow(dpy, active_frame);
    }

    // ── MotionNotify ────────────────────────────────────────────────────────
    else if (ev.type == MotionNotify && active_frame != None)
    {
        if (!window_alive(dpy, active_frame)) {
            hide_tile_overlay(dpy);
            active_frame = None;
            return;
        }

        int dx = ev.xmotion.x_root - start_mouse.x_root;
        int dy = ev.xmotion.y_root - start_mouse.y_root;

        if (win_pressed) {
            // Resize — no tiling during resize
            if (current_zone != ZONE_NONE) hide_tile_overlay(dpy);
            int nw = std::max(120, start_attrs.width  + dx);
            int nh = std::max( 60, start_attrs.height + dy);
            XMoveResizeWindow(dpy, active_frame, start_attrs.x, start_attrs.y, nw, nh);
            if (frames.count(active_frame))
                XMoveResizeWindow(dpy, frames[active_frame], 4, 32, nw - 8, nh - 40);
        } else {
            // Move — update position and check tile zones
            XMoveWindow(dpy, active_frame, start_attrs.x + dx, start_attrs.y + dy);

            int sw = DisplayWidth(dpy,  DefaultScreen(dpy));
            int sh = DisplayHeight(dpy, DefaultScreen(dpy));
            TileZone zone = detect_zone(ev.xmotion.x_root, ev.xmotion.y_root, sw, sh);

            if (zone != current_zone) {
                current_zone = zone;
                if (zone != ZONE_NONE)
                    show_tile_overlay(dpy, zone_rect(zone, sw, sh));
                else
                    hide_tile_overlay(dpy);
            } else if (zone != ZONE_NONE && tile_overlay != None) {
                // Keep overlay above the moving frame
                XRaiseWindow(dpy, tile_overlay);
            }
        }
    }

    // ── ButtonRelease ────────────────────────────────────────────────────────
    else if (ev.type == ButtonRelease)
    {
        if (active_frame != None && current_zone != ZONE_NONE)
            apply_tile(dpy, active_frame, current_zone);
        hide_tile_overlay(dpy);
        active_frame = None;
    }

    // ── UnmapNotify ─────────────────────────────────────────────────────────
    else if (ev.type == UnmapNotify)
    {
        Window w = ev.xunmap.window;
        auto it  = frames.find(w);
        if (it == frames.end()) {
            for (auto fit = frames.begin(); fit != frames.end(); ++fit)
                if (fit->second == w) { it = fit; break; }
        }
        if (it == frames.end()) return;
        XUnmapWindow(dpy, it->first);
    }

    // ── DestroyNotify ────────────────────────────────────────────────────────
    else if (ev.type == DestroyNotify)
    {
        Window w = ev.xdestroywindow.window;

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

        for (auto fit = frames.begin(); fit != frames.end(); ++fit) {
            if (fit->second == w) {
                Window frame = fit->first;
                remove_task(w);
                draw_taskbar(dpy);
                XDestroyWindow(dpy, frame);
                saved_geometries.erase(frame);
                is_maximized.erase(frame);
                if (active_frame == frame) active_frame = None;
                frames.erase(fit);
                break;
            }
        }
    }

    // ── ConfigureRequest ─────────────────────────────────────────────────────
    else if (ev.type == ConfigureRequest)
    {
        XConfigureRequestEvent& cr = ev.xconfigurerequest;
        Window frame = frame_of(cr.window);

        if (frame != None && window_alive(dpy, frame)) {
            // Framed window: we own the geometry — never let the client
            // reposition/resize itself directly, as it is reparented and its
            // X/Y are frame-local, not root-local.

            // Maximized windows ignore all size/position requests; just echo
            // the current size back so the app stops asking.
            if (is_maximized.count(frame) && is_maximized[frame]) {
                XWindowAttributes ca{};
                x_error_occurred = false;
                XGetWindowAttributes(dpy, cr.window, &ca);
                XSync(dpy, False);
                if (!x_error_occurred) {
                    XWindowAttributes fa{};
                    XGetWindowAttributes(dpy, frame, &fa);
                    XSync(dpy, False);
                    XEvent cfg{};
                    cfg.xconfigure.type              = ConfigureNotify;
                    cfg.xconfigure.send_event        = True;
                    cfg.xconfigure.display           = dpy;
                    cfg.xconfigure.event             = cr.window;
                    cfg.xconfigure.window            = cr.window;
                    cfg.xconfigure.x                 = fa.x + 4;
                    cfg.xconfigure.y                 = fa.y + 32;
                    cfg.xconfigure.width             = ca.width;
                    cfg.xconfigure.height            = ca.height;
                    cfg.xconfigure.border_width      = 0;
                    cfg.xconfigure.above             = None;
                    cfg.xconfigure.override_redirect = False;
                    XSendEvent(dpy, cr.window, False, StructureNotifyMask, &cfg);
                }
                return;
            }

            int sw = DisplayWidth(dpy,  DefaultScreen(dpy));
            int sh = DisplayHeight(dpy, DefaultScreen(dpy));
            const int max_cw = sw - 8;
            const int max_ch = sh - BAR_H - 40;

            x_error_occurred = false;
            XWindowAttributes fa{};
            XGetWindowAttributes(dpy, frame, &fa);
            XSync(dpy, False);
            if (x_error_occurred) return;

            // Compute new frame geometry, defaulting to current values.
            int fx = fa.x, fy = fa.y, fw = fa.width, fh = fa.height;
            if (cr.value_mask & CWX)      fx = cr.x - 4;
            if (cr.value_mask & CWY)      fy = cr.y - 32;
            if (cr.value_mask & CWWidth)  fw = cr.width  + 8;
            if (cr.value_mask & CWHeight) fh = cr.height + 40;

            // Clamp to usable area; oversized → maximize.
            bool now_oversized = (fw - 8 > max_cw) || (fh - 40 > max_ch);
            if (now_oversized) {
                maximize_window(dpy, cr.window);
                saved_geometries[frame] = {
                    (sw - 800) / 2, (sh - 640) / 2, 808, 640
                };
                return;
            }

            // Move/resize the frame; keep client pinned at (4,32) inside it.
            int cw = fw - 8, ch = fh - 40;
            XMoveResizeWindow(dpy, frame,     fx,  fy, fw,  fh);
            XMoveResizeWindow(dpy, cr.window,  4,  32, cw,  ch);

            // ICCCM synthetic ConfigureNotify with root-relative position.
            XEvent cfg{};
            cfg.xconfigure.type              = ConfigureNotify;
            cfg.xconfigure.send_event        = True;
            cfg.xconfigure.display           = dpy;
            cfg.xconfigure.event             = cr.window;
            cfg.xconfigure.window            = cr.window;
            cfg.xconfigure.x                 = fx + 4;
            cfg.xconfigure.y                 = fy + 32;
            cfg.xconfigure.width             = cw;
            cfg.xconfigure.height            = ch;
            cfg.xconfigure.border_width      = 0;
            cfg.xconfigure.above             = None;
            cfg.xconfigure.override_redirect = False;
            XSendEvent(dpy, cr.window, False, StructureNotifyMask, &cfg);
            return;
        }

        // Unframed window (override_redirect, dock, etc.) — pass through as-is.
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
