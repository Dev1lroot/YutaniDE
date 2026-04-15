#include "wm.h"
#include "taskbar.h"
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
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
static Window             focused_frame = None; // currently focused, for draw highlighting
static Window             drag_frame    = None; // frame whose titlebar is being dragged/resized
static XButtonEvent       start_mouse;
static XWindowAttributes  start_attrs;
bool win_pressed = false;

struct WindowGeometry { int x, y, width, height; };
static std::map<Window, WindowGeometry> saved_geometries;
static std::map<Window, bool>           is_maximized;

static const int BTN_SIZE = 20;
static const int BTN_Y    = 6;
static const int BAR_H    = 40;

// ── Resize state ─────────────────────────────
enum ResizeDir { RD_NONE=0, RD_N, RD_NE, RD_E, RD_SE, RD_S, RD_SW, RD_W, RD_NW };
static ResizeDir resize_dir = RD_NONE;
static bool      is_resize  = false;

// ── Cursors ───────────────────────────────────
static Cursor cursor_normal      = None;
static Cursor cursor_move        = None;
static Cursor cursor_resize[9]   = {};   // indexed by ResizeDir (1..8)

static Window frame_of(Window client)
{
    for (auto const& [f, w] : frames)
        if (w == client) return f;
    return None;
}

// Returns the resize direction for cursor position (cx,cy) inside a frame of
// size (fw,fh).  The invisible resize zone is the outermost 16 px on every side.
static ResizeDir detect_resize_dir(int cx, int cy, int fw, int fh)
{
    const int Z = 16;
    bool L = cx < Z,       R = cx >= fw - Z;
    bool T = cy < Z,       B = cy >= fh - Z;
    if (L && T) return RD_NW;
    if (R && T) return RD_NE;
    if (L && B) return RD_SW;
    if (R && B) return RD_SE;
    if (L)      return RD_W;
    if (R)      return RD_E;
    if (T)      return RD_N;
    if (B)      return RD_S;
    return RD_NONE;
}

static Cursor dir_cursor(ResizeDir d)
{
    if (d == RD_NONE || cursor_resize[d] == None) return cursor_normal;
    return cursor_resize[d];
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

    // Cursors
    cursor_normal        = XCreateFontCursor(dpy, XC_left_ptr);
    cursor_move          = XCreateFontCursor(dpy, XC_fleur);
    cursor_resize[RD_N]  = XCreateFontCursor(dpy, XC_top_side);
    cursor_resize[RD_NE] = XCreateFontCursor(dpy, XC_top_right_corner);
    cursor_resize[RD_E]  = XCreateFontCursor(dpy, XC_right_side);
    cursor_resize[RD_SE] = XCreateFontCursor(dpy, XC_bottom_right_corner);
    cursor_resize[RD_S]  = XCreateFontCursor(dpy, XC_bottom_side);
    cursor_resize[RD_SW] = XCreateFontCursor(dpy, XC_bottom_left_corner);
    cursor_resize[RD_W]  = XCreateFontCursor(dpy, XC_left_side);
    cursor_resize[RD_NW] = XCreateFontCursor(dpy, XC_top_left_corner);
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

    bool is_active = (frame == focused_frame);
    unsigned long title_col  = is_active ? 0x525252 : 0x3C3C3C;
    unsigned long border_col = is_active ? 0x484848 : 0x333333;

    // Title bar
    XSetForeground(dpy, gc, title_col);
    XFillRectangle(dpy, frame, gc, 0, 0, attrs.width, 32);

    // Side and bottom borders — repaint so active/inactive colour takes effect
    XSetForeground(dpy, gc, border_col);
    XFillRectangle(dpy, frame, gc, 0, 32, 4, attrs.height - 32);                 // left
    XFillRectangle(dpy, frame, gc, attrs.width - 4, 32, 4, attrs.height - 32);   // right
    XFillRectangle(dpy, frame, gc, 0, attrs.height - 8, attrs.width, 8);         // bottom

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

    // Clamp spawn position so no part of the frame starts off-screen.
    int fw = cw + 8, fh = ch + 40;
    int fx = std::max(0, std::min(attrs.x, sw - fw));
    int fy = std::max(0, std::min(attrs.y, sh - BAR_H - fh));

    x_error_occurred = false;
    Window frame = XCreateSimpleWindow(
        dpy, DefaultRootWindow(dpy),
        fx, fy,
        fw, fh,
        0, 0, 0x2E2E2E);
    XSync(dpy, False);
    if (x_error_occurred || frame == None) return;

    saved_geometries[frame] = {fx, fy, fw, fh};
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

    // Passive button grab on the frame: captures clicks anywhere in the frame
    // subtree (including the client child) for click-to-focus.  GrabModeSync
    // freezes the pointer until XAllowEvents is called in the ButtonPress handler.
    XGrabButton(dpy, AnyButton, AnyModifier, frame, False,
                ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                GrabModeSync, GrabModeAsync, None,
                cursor_normal != None ? cursor_normal : None);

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
        cfg.xconfigure.x                 = fx + 4;    // root-relative
        cfg.xconfigure.y                 = fy + 32;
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

// Returns true if candidate_client is a transient-for child of parent_client.
// Checks WM_TRANSIENT_FOR (ICCCM) and _NET_WM_TRANSIENT_FOR (EWMH), and also
// accepts the frame XID as a match target (GTK may store the frame, not the client).
static bool is_transient_for(Display* dpy, Window candidate_client,
                              Window parent_client, Window parent_frame)
{
    // ICCCM hint
    Window tf = None;
    x_error_occurred = false;
    XGetTransientForHint(dpy, candidate_client, &tf);
    XSync(dpy, False);
    if (!x_error_occurred && (tf == parent_client || tf == parent_frame))
        return true;

    // EWMH hint (_NET_WM_TRANSIENT_FOR)
    Atom atom = XInternAtom(dpy, "_NET_WM_TRANSIENT_FOR", False);
    Atom actual_type; int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char* prop = nullptr;
    if (XGetWindowProperty(dpy, candidate_client, atom, 0, 1, False, XA_WINDOW,
                           &actual_type, &actual_format, &nitems, &bytes_after,
                           &prop) == Success && prop) {
        Window net_tf = *(Window*)prop;
        XFree(prop);
        if (net_tf == parent_client || net_tf == parent_frame)
            return true;
    }
    return false;
}

void minimize_window(Display* dpy, Window client)
{
    Window frame = frame_of(client);
    if (frame == None) return;
    XUnmapWindow(dpy, frame);

    // Also hide every window that is transient for this client.
    for (auto const& [f, c] : frames) {
        if (c == client) continue;
        if (is_transient_for(dpy, c, client, frame))
            XUnmapWindow(dpy, f);
    }

    if (focused_frame == frame) focused_frame = None;
    if (drag_frame    == frame) drag_frame    = None;
}

void restore_window(Display* dpy, Window client)
{
    Window frame = frame_of(client);
    if (frame == None) return;

    XMapRaised(dpy, frame);
    XMapRaised(dpy, client);
    XSetInputFocus(dpy, client, RevertToPointerRoot, CurrentTime);

    // Restore every window that is transient for this client.
    for (auto const& [f, c] : frames) {
        if (c == client) continue;
        if (is_transient_for(dpy, c, client, frame)) {
            XMapRaised(dpy, f);
            XMapRaised(dpy, c);
        }
    }

    // Update focused frame and redraw everything.
    focused_frame = frame;
    for (auto const& [f, _] : frames)
        draw_frame(dpy, f);
    set_current_task(client);
    draw_taskbar(dpy);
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
    // XGrabButton routes clicks on the client child here too (with Sync mode).
    // We MUST call XAllowEvents on every path to unfreeze the pointer.
    else if (ev.type == ButtonPress && frames.count(ev.xbutton.window))
    {
        Window frame  = ev.xbutton.window;
        Window client = frames[frame];

        if (!window_alive(dpy, frame)) {
            XAllowEvents(dpy, AsyncPointer, CurrentTime);
            return;
        }

        x_error_occurred = false;
        XWindowAttributes attrs{};
        XGetWindowAttributes(dpy, frame, &attrs);
        XSync(dpy, False);
        if (x_error_occurred) {
            XAllowEvents(dpy, AsyncPointer, CurrentTime);
            return;
        }

        // ── Focus this frame ──────────────────────────────────────────────
        if (focused_frame != frame) {
            focused_frame = frame;
            XRaiseWindow(dpy, frame);
            XSetInputFocus(dpy, client, RevertToPointerRoot, CurrentTime);
            for (auto const& [f, _] : frames)
                draw_frame(dpy, f);
            set_current_task(client);
            draw_taskbar(dpy);
        } else {
            XRaiseWindow(dpy, frame);
        }

        int cx = ev.xbutton.x, cy = ev.xbutton.y;

        // ── Titlebar buttons ──────────────────────────────────────────────
        if (cy >= BTN_Y && cy <= BTN_Y + BTN_SIZE)
        {
            // Close
            if (cx >= attrs.width - 26 && cx <= attrs.width - 6)
            {
                if (window_alive(dpy, client)) {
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
                }
                XAllowEvents(dpy, AsyncPointer, CurrentTime);
                return;
            }

            // Maximize
            if (cx >= attrs.width - 52 && cx <= attrs.width - 32) {
                maximize_window(dpy, client);
                XAllowEvents(dpy, AsyncPointer, CurrentTime);
                return;
            }

            // Minimize
            if (cx >= attrs.width - 78 && cx <= attrs.width - 58) {
                minimize_window(dpy, client);
                XAllowEvents(dpy, AsyncPointer, CurrentTime);
                return;
            }
        }

        // ── Determine drag type ───────────────────────────────────────────
        bool in_titlebar = (cy < 32);
        is_resize  = false;
        resize_dir = RD_NONE;

        if (!in_titlebar && win_pressed) {
            // Win held in client/border area → check 16 px resize zone
            resize_dir = detect_resize_dir(cx, cy, attrs.width, attrs.height);
            if (resize_dir != RD_NONE) is_resize = true;
        }

        if (!in_titlebar && !win_pressed) {
            // Plain click on client content — just focus, pass click through.
            XAllowEvents(dpy, ReplayPointer, CurrentTime);
            return;
        }

        // ── Start drag — cursor was pressed on the titlebar (or Win+resize) ─
        drag_frame = frame;
        start_mouse = ev.xbutton;
        x_error_occurred = false;
        XGetWindowAttributes(dpy, frame, &start_attrs);
        XSync(dpy, False);
        if (x_error_occurred) {
            drag_frame = None;
            XAllowEvents(dpy, AsyncPointer, CurrentTime);
            return;
        }

        // Change the grab cursor to reflect the operation.
        Cursor drag_cur = is_resize ? dir_cursor(resize_dir) : cursor_move;
        XChangeActivePointerGrab(dpy,
            ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
            drag_cur, CurrentTime);

        // Unfreeze pointer (keep grab active for MotionNotify/ButtonRelease).
        XAllowEvents(dpy, AsyncPointer, CurrentTime);
    }

    // ── MotionNotify ────────────────────────────────────────────────────────
    else if (ev.type == MotionNotify)
    {
        // ── Hover cursor hints (no drag in progress) ──────────────────────
        if (drag_frame == None && frames.count(ev.xmotion.window)
            && cursor_normal != None)
        {
            Window f = ev.xmotion.window;
            if (win_pressed) {
                x_error_occurred = false;
                XWindowAttributes fa{};
                XGetWindowAttributes(dpy, f, &fa);
                XSync(dpy, False);
                if (!x_error_occurred) {
                    ResizeDir d = detect_resize_dir(
                        ev.xmotion.x, ev.xmotion.y, fa.width, fa.height);
                    XDefineCursor(dpy, f, d != RD_NONE ? dir_cursor(d) : cursor_normal);
                }
            } else {
                XDefineCursor(dpy, f, cursor_normal);
            }
        }

        if (drag_frame == None) return;

        // ── Drag in progress ──────────────────────────────────────────────
        if (!window_alive(dpy, drag_frame)) {
            hide_tile_overlay(dpy);
            drag_frame = None;
            return;
        }

        int dx = ev.xmotion.x_root - start_mouse.x_root;
        int dy = ev.xmotion.y_root - start_mouse.y_root;

        if (is_resize) {
            // Directional resize — no tiling overlay during resize
            if (current_zone != ZONE_NONE) hide_tile_overlay(dpy);

            int nx = start_attrs.x, ny = start_attrs.y;
            int nw = start_attrs.width, nh = start_attrs.height;

            switch (resize_dir) {
                case RD_E:
                    nw = std::max(120, nw + dx);
                    break;
                case RD_S:
                    nh = std::max(80, nh + dy);
                    break;
                case RD_SE:
                    nw = std::max(120, nw + dx);
                    nh = std::max(80,  nh + dy);
                    break;
                case RD_N:
                    nh = std::max(80, nh - dy);
                    ny = start_attrs.y + (start_attrs.height - nh);
                    break;
                case RD_W:
                    nw = std::max(120, nw - dx);
                    nx = start_attrs.x + (start_attrs.width - nw);
                    break;
                case RD_NW:
                    nw = std::max(120, nw - dx);
                    nh = std::max(80,  nh - dy);
                    nx = start_attrs.x + (start_attrs.width  - nw);
                    ny = start_attrs.y + (start_attrs.height - nh);
                    break;
                case RD_NE:
                    nw = std::max(120, nw + dx);
                    nh = std::max(80,  nh - dy);
                    ny = start_attrs.y + (start_attrs.height - nh);
                    break;
                case RD_SW:
                    nw = std::max(120, nw - dx);
                    nh = std::max(80,  nh + dy);
                    nx = start_attrs.x + (start_attrs.width - nw);
                    break;
                default: break;
            }

            XMoveResizeWindow(dpy, drag_frame, nx, ny, nw, nh);
            if (frames.count(drag_frame))
                XMoveResizeWindow(dpy, frames[drag_frame], 4, 32, nw - 8, nh - 40);

        } else {
            // Move — deactivate maximized state the moment the window actually moves
            if (dx != 0 || dy != 0) {
                if (is_maximized.count(drag_frame) && is_maximized[drag_frame])
                    is_maximized[drag_frame] = false;
            }

            // Clamp so titlebar always stays on-screen
            int sw = DisplayWidth(dpy,  DefaultScreen(dpy));
            int sh = DisplayHeight(dpy, DefaultScreen(dpy));

            int nx = start_attrs.x + dx;
            int ny = std::max(0, start_attrs.y + dy);   // never above top edge

            XMoveWindow(dpy, drag_frame, nx, ny);

            TileZone zone = detect_zone(ev.xmotion.x_root, ev.xmotion.y_root, sw, sh);

            if (zone != current_zone) {
                current_zone = zone;
                if (zone != ZONE_NONE)
                    show_tile_overlay(dpy, zone_rect(zone, sw, sh));
                else
                    hide_tile_overlay(dpy);
            } else if (zone != ZONE_NONE && tile_overlay != None) {
                XRaiseWindow(dpy, tile_overlay);
            }
        }
    }

    // ── ButtonRelease ────────────────────────────────────────────────────────
    else if (ev.type == ButtonRelease)
    {
        if (drag_frame != None && current_zone != ZONE_NONE)
            apply_tile(dpy, drag_frame, current_zone);
        hide_tile_overlay(dpy);
        if (drag_frame != None && cursor_normal != None)
            XDefineCursor(dpy, drag_frame, cursor_normal);
        is_resize  = false;
        resize_dir = RD_NONE;
        drag_frame = None;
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
            if (focused_frame == w) focused_frame = None;
            if (drag_frame    == w) drag_frame    = None;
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
                if (focused_frame == frame) focused_frame = None;
                if (drag_frame    == frame) drag_frame    = None;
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

            // Force off-screen windows back onto the visible area and remap.
            bool was_offscreen = (fx < 0 || fy < 0);
            fx = std::max(0, fx);
            fy = std::max(0, fy);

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

            // If the window was off-screen, force it back into view.
            if (was_offscreen) {
                XMapRaised(dpy, frame);
                XMapRaised(dpy, cr.window);
            }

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
