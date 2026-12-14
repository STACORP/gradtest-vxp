// ============================================================================
// Application: MRE 16-bit Glassy UI Demo (List / Square Grid / LSK Popup)
// Target: MediaTek MRE 2.0 / 2.5 / 3.0 (RGB565)
// ============================================================================

#include <string.h>
#include <stdio.h>

#include "vmsys.h"
#include "vmio.h"
#include "vmgraph.h"
#include "vmchset.h"
#include "vmstdlib.h"

// ============================================================================
// Types & State
// ============================================================================
#define DEMO_ITEM_COUNT 9
#define POPUP_OPT_COUNT 4

enum UIViewMode {
    VIEW_LIST = 0,
    VIEW_GRID = 1
};

struct DemoItem {
    const char* title;
    const char* subtitle;
    VMUINT8 icon_id;
};

static const DemoItem g_items[DEMO_ITEM_COUNT] = {
    { "Audio Player",  "MP3 / MIDI",   0 },
    { "My Files",      "Memory Card",  1 },
    { "FM Radio",      "87.5 - 108",   2 },
    { "Photo Album",   "240x320 JPG",  3 },
    { "Voice Memo",    "AMR / WAV",    4 },
    { "Notes",         "Text Pad",     5 },
    { "World Clock",   "UTC +00:00",   6 },
    { "Calculator",    "Standard",     7 },
    { "Display",       "Glass Theme",  8 }
};

struct GlassApp {
    VMINT layer_hdl;
    VMUINT16* fb;
    int sw, sh;
    int font_h, font_base;
    int header_h, footer_h;

    UIViewMode view_mode;
    int cursor;
    int list_scroll;

    bool lsk_open;
    int popup_cursor;
    bool soft_gloss; // toggle between crisp/high and soft gloss intensity
};

static GlassApp g_app;

// Single theme: "Obsidian & Champagne Glass" (RGB888 base colors)
static const VMUINT8 TH_BG_TOP[3]     = {  14,  24,  44 }; // Deep midnight navy
static const VMUINT8 TH_BG_BOT[3]     = {  28,  72,  94 }; // Steel ocean teal
static const VMUINT8 TH_GLASS_DARK[3] = {   8,  14,  24 }; // Smoked dark glass
static const VMUINT8 TH_GLASS_HI[3]   = { 225, 240, 255 }; // Ice-white specular
static const VMUINT8 TH_GOLD_TOP[3]   = { 255, 242, 200 }; // Warm pearl top sheen
static const VMUINT8 TH_GOLD_BOT[3]   = { 195, 162,  95 }; // Champagne gold lower glass
static const VMUINT8 TH_ACCENT[3]     = { 120, 215, 255 }; // Subtle cyan glow

// 4x4 Bayer dither matrix (0..15) to eliminate 16-bit RGB565 gradient banding
static const VMUINT8 BAYER_4X4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 }
};

// ============================================================================
// 16-bit RGB565 Pixel & Transparency Primitives
// ============================================================================
static vm_graphic_color make_gdi_color(VMUINT8 r, VMUINT8 g, VMUINT8 b) {
    vm_graphic_color c;
    c.vm_color_565 = VM_COLOR_888_TO_565(r, g, b);
    c.vm_color_888 = ((VMUINT32)b << 16) | ((VMUINT32)g << 8) | (VMUINT32)r;
    return c;
}

static VMUINT16 pack_565_dithered(int r, int g, int b, int x, int y) {
    int d = (int)BAYER_4X4[y & 3][x & 3];
    // Add scaled dither noise before quantizing to 5-6-5 bits
    r += (d * 8) / 16 - 4;
    g += (d * 4) / 16 - 2;
    b += (d * 8) / 16 - 4;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (VMUINT16)VM_COLOR_888_TO_565(r, g, b);
}

// Safe, fast 5-bit alpha blend on RGB565 (alpha: 0..255)
static VMUINT16 blend_565(VMUINT16 dst, VMUINT16 src, int alpha) {
    if (alpha <= 0) return dst;
    if (alpha >= 255) return src;
    int a32 = (alpha + 4) >> 3;
    if (a32 <= 0) return dst;
    if (a32 >= 32) return src;
    int inv = 32 - a32;

    VMUINT32 d_rb = dst & 0xF81F;
    VMUINT32 s_rb = src & 0xF81F;
    VMUINT32 rb = ((d_rb * (VMUINT32)inv + s_rb * (VMUINT32)a32) >> 5) & 0xF81F;

    VMUINT32 d_g = dst & 0x07E0;
    VMUINT32 s_g = src & 0x07E0;
    VMUINT32 g = ((d_g * (VMUINT32)inv + s_g * (VMUINT32)a32) >> 5) & 0x07E0;

    return (VMUINT16)(rb | g);
}

static void put_blend_px(int x, int y, VMUINT16 src565, int alpha) {
    if (!g_app.fb || x < 0 || y < 0 || x >= g_app.sw || y >= g_app.sh) return;
    VMUINT16* p = &g_app.fb[y * g_app.sw + x];
    *p = blend_565(*p, src565, alpha);
}

// Fill a solid-color translucent rectangle over the 16-bit buffer
static void fill_alpha_rect(int x, int y, int w, int h, const VMUINT8 rgb[3], int alpha) {
    if (!g_app.fb || w <= 0 || h <= 0 || alpha <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w > g_app.sw) ? g_app.sw : (x + w);
    int y1 = (y + h > g_app.sh) ? g_app.sh : (y + h);
    VMUINT16 src565 = (VMUINT16)VM_COLOR_888_TO_565(rgb[0], rgb[1], rgb[2]);

    for (int py = y0; py < y1; py++) {
        VMUINT16* row = &g_app.fb[py * g_app.sw];
        for (int px = x0; px < x1; px++) {
            row[px] = blend_565(row[px], src565, alpha);
        }
    }
}

// Horizontal line that is brighter toward the horizontal center and fades to 0 at edges
static void draw_center_glow_hline(int x, int y, int w, const VMUINT8 rgb[3], int max_alpha) {
    if (!g_app.fb || y < 0 || y >= g_app.sh || w <= 1 || max_alpha <= 0) return;
    VMUINT16 src565 = (VMUINT16)VM_COLOR_888_TO_565(rgb[0], rgb[1], rgb[2]);
    VMUINT16* row = &g_app.fb[y * g_app.sw];
    int half = w / 2;
    if (half < 1) half = 1;
    int half_sq = half * half;

    for (int i = 0; i < w; i++) {
        int px = x + i;
        if (px < 0 || px >= g_app.sw) continue;
        int d = i - half;
        if (d < 0) d = -d;
        int factor = half_sq - d * d; // Parabolic falloff: 1.0 at center -> 0.0 at edges
        if (factor <= 0) continue;
        int a = (max_alpha * factor) / half_sq;
        row[px] = blend_565(row[px], src565, a);
    }
}

// Vertical line that is brighter toward the vertical center and fades to 0 at top/bottom
static void draw_center_glow_vline(int x, int y, int h, const VMUINT8 rgb[3], int max_alpha) {
    if (!g_app.fb || x < 0 || x >= g_app.sw || h <= 1 || max_alpha <= 0) return;
    VMUINT16 src565 = (VMUINT16)VM_COLOR_888_TO_565(rgb[0], rgb[1], rgb[2]);
    int half = h / 2;
    if (half < 1) half = 1;
    int half_sq = half * half;

    for (int i = 0; i < h; i++) {
        int py = y + i;
        if (py < 0 || py >= g_app.sh) continue;
        int d = i - half;
        if (d < 0) d = -d;
        int factor = half_sq - d * d;
        if (factor <= 0) continue;
        int a = (max_alpha * factor) / half_sq;
        VMUINT16* p = &g_app.fb[py * g_app.sw + x];
        *p = blend_565(*p, src565, a);
    }
}

// Glassy 2-tier selection bar (brighter toward center, like the phone's menu highlight)
static void draw_glass_highlight_bar(int x, int y, int w, int h, bool warm_gold) {
    if (!g_app.fb || w <= 2 || h <= 4) return;
    int half_x = w / 2; if (half_x < 1) half_x = 1;
    int half_x_sq = half_x * half_x;
    int split_y = h / 2;

    int boost = g_app.soft_gloss ? 75 : 105;
    const VMUINT8* top_col = warm_gold ? TH_GOLD_TOP : TH_GLASS_HI;
    const VMUINT8* bot_col = warm_gold ? TH_GOLD_BOT : TH_ACCENT;
    VMUINT16 c_top = (VMUINT16)VM_COLOR_888_TO_565(top_col[0], top_col[1], top_col[2]);
    VMUINT16 c_bot = (VMUINT16)VM_COLOR_888_TO_565(bot_col[0], bot_col[1], bot_col[2]);

    for (int ry = 0; ry < h; ry++) {
        int py = y + ry;
        if (py < 0 || py >= g_app.sh) continue;
        VMUINT16* row = &g_app.fb[py * g_app.sw];

        // Vertical glass profile: upper half bright sheen, lower half richer tint
        int v_alpha;
        VMUINT16 src565;
        if (ry < split_y) {
            src565 = c_top;
            v_alpha = boost + ((split_y - ry) * 55) / (split_y > 0 ? split_y : 1);
        } else {
            src565 = c_bot;
            int rem = h - split_y;
            v_alpha = (boost * 72) / 100 + ((ry - split_y) * 35) / (rem > 0 ? rem : 1);
        }

        for (int rx = 0; rx < w; rx++) {
            int px = x + rx;
            if (px < 0 || px >= g_app.sw) continue;
            int dx = rx - half_x;
            int hx_factor = half_x_sq - (dx * dx * 3) / 4; // Retain ~25% at edges, 100% in center
            if (hx_factor < 0) hx_factor = 0;
            int a = (v_alpha * hx_factor) / half_x_sq;
            row[px] = blend_565(row[px], src565, a);
        }
    }

    // Crisp center-bright specular top & bottom rim lines
    draw_center_glow_hline(x, y,     w, TH_GLASS_HI, g_app.soft_gloss ? 175 : 225);
    draw_center_glow_hline(x, y + 1, w, TH_GLASS_HI, g_app.soft_gloss ?  70 : 100);
    draw_center_glow_hline(x, y + h - 1, w, warm_gold ? TH_GOLD_TOP : TH_ACCENT, 165);
}

// Smoked glass panel (for Header, Footer, Grid Tiles, Popup)
static void draw_glass_panel(int x, int y, int w, int h, int base_alpha, bool top_gloss) {
    fill_alpha_rect(x, y, w, h, TH_GLASS_DARK, base_alpha);
    if (top_gloss && h > 6) {
        int sheen_h = h / 2;
        for (int ry = 0; ry < sheen_h; ry++) {
            int a = ((sheen_h - ry) * (g_app.soft_gloss ? 26 : 42)) / sheen_h;
            fill_alpha_rect(x, y + ry, w, 1, TH_GLASS_HI, a);
        }
    }
    draw_center_glow_hline(x, y, w, TH_GLASS_HI, 170);
    draw_center_glow_hline(x, y + h - 1, w, TH_ACCENT, 95);
    draw_center_glow_vline(x, y, h, TH_GLASS_HI, 65);
    draw_center_glow_vline(x + w - 1, y, h, TH_GLASS_HI, 65);
}

// Dithered 16-bit diagonal gradient background + subtle ambient light bloom
static void draw_diagonal_glass_backdrop() {
    if (!g_app.fb) return;
    int sw = g_app.sw, sh = g_app.sh;
    int denom = (sw + sh - 2);
    if (denom < 1) denom = 1;

    // Subtle radial bloom center so transparency reads clearly across the screen
    int cx = (sw * 5) / 8;
    int cy = (sh * 3) / 7;
    int max_r2 = (sw * sw + sh * sh) / 5;
    if (max_r2 < 1) max_r2 = 1;

    for (int y = 0; y < sh; y++) {
        VMUINT16* row = &g_app.fb[y * sw];
        int dy = y - cy;
        int dy2 = dy * dy;
        for (int x = 0; x < sw; x++) {
            int t = ((x + y) * 256) / denom;
            int r = TH_BG_TOP[0] + (((int)TH_BG_BOT[0] - TH_BG_TOP[0]) * t) / 256;
            int g = TH_BG_TOP[1] + (((int)TH_BG_BOT[1] - TH_BG_TOP[1]) * t) / 256;
            int b = TH_BG_TOP[2] + (((int)TH_BG_BOT[2] - TH_BG_TOP[2]) * t) / 256;

            int dx = x - cx;
            int r2 = dx * dx + dy2;
            if (r2 < max_r2) {
                int glow = ((max_r2 - r2) * 34) / max_r2;
                r += glow / 2;
                g += glow;
                b += glow + glow / 3;
            }
            row[x] = pack_565_dithered(r, g, b, x, y);
        }
    }

    // Two subtle diagonal translucent light ribbons in the background
    draw_center_glow_hline(0, sh / 3, sw, TH_ACCENT, 48);
    draw_center_glow_hline(0, (sh * 2) / 3, sw, TH_GOLD_TOP, 38);
}

// ============================================================================
// Minimalist Vector/Pixel Icons (No external resources required)
// ============================================================================
static void draw_glass_icon(int cx, int cy, int size, VMUINT8 icon_id, bool selected) {
    int r = size / 2;
    if (r < 4) r = 4;
    const VMUINT8* c_fg = selected ? TH_GOLD_TOP : TH_GLASS_HI;
    const VMUINT8* c_ac = selected ? TH_GOLD_BOT : TH_ACCENT;
    VMUINT16 fg565 = (VMUINT16)VM_COLOR_888_TO_565(c_fg[0], c_fg[1], c_fg[2]);
    VMUINT16 ac565 = (VMUINT16)VM_COLOR_888_TO_565(c_ac[0], c_ac[1], c_ac[2]);

    // Soft glowing orb backing behind icon
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r * r) {
                int a = ((r * r - d2) * (selected ? 90 : 45)) / (r * r);
                put_blend_px(cx + dx, cy + dy, ac565, a);
            }
        }
    }

    // Simple crisp glyph inside icon
    switch (icon_id % 3) {
        case 0: // Musical note / media glyph
            fill_alpha_rect(cx - 2, cy - 4, 2, 7, c_fg, 230);
            fill_alpha_rect(cx - 2, cy - 4, 6, 2, c_fg, 230);
            fill_alpha_rect(cx + 2, cy - 3, 2, 5, c_fg, 230);
            fill_alpha_rect(cx - 5, cy + 1, 4, 3, c_fg, 235);
            fill_alpha_rect(cx + 1, cy + 1, 3, 3, c_fg, 235);
            break;
        case 1: // Folder / file glyph
            fill_alpha_rect(cx - 5, cy - 4, 4, 2, c_ac, 230);
            fill_alpha_rect(cx - 5, cy - 2, 10, 7, c_fg, 210);
            draw_center_glow_hline(cx - 5, cy - 2, 10, TH_GLASS_HI, 240);
            break;
        default: // Dial / gear / utility glyph
            for (int a = -4; a <= 4; a++) {
                put_blend_px(cx + a, cy - 4, fg565, 220);
                put_blend_px(cx + a, cy + 4, fg565, 220);
                put_blend_px(cx - 4, cy + a, fg565, 220);
                put_blend_px(cx + 4, cy + a, fg565, 220);
            }
            fill_alpha_rect(cx - 1, cy - 1, 3, 3, c_ac, 240);
            break;
    }
}

// ============================================================================
// Text Helpers
// ============================================================================
static void ascii_to_ucs2(VMWSTR dst, int max_chars, const char* src) {
    int i = 0;
    while (src && src[i] && i < max_chars - 1) { dst[i] = (VMWCHAR)(unsigned char)src[i]; i++; }
    dst[i] = 0;
}

static void draw_ascii_text(int x, int y, const char* s, VMUINT8 r, VMUINT8 g, VMUINT8 b) {
    VMWCHAR buf[64];
    ascii_to_ucs2(buf, 64, s);
    vm_graphic_color c = make_gdi_color(r, g, b);
    vm_graphic_setcolor(&c);
    vm_graphic_textout_to_layer_by_baseline(g_app.layer_hdl, x, y, buf, vm_wstrlen(buf), g_app.font_base);
}

static int measure_ascii_width(const char* s) {
    VMWCHAR buf[64];
    ascii_to_ucs2(buf, 64, s);
    return vm_graphic_get_string_width(buf);
}

// ============================================================================
// UI Rendering: List, Square Grid, and LSK Glass Popup
// ============================================================================
static void render_list_view(int top_y, int bot_y) {
    int row_h = g_app.font_h + 8;
    if (row_h < 22) row_h = 22;
    int body_h = bot_y - top_y;
    int vis = body_h / row_h;
    if (vis < 1) vis = 1;

    if (g_app.cursor < g_app.list_scroll) g_app.list_scroll = g_app.cursor;
    if (g_app.cursor >= g_app.list_scroll + vis) g_app.list_scroll = g_app.cursor - vis + 1;
    if (g_app.list_scroll < 0) g_app.list_scroll = 0;

    // Subtle smoked glass container behind list
    fill_alpha_rect(4, top_y + 2, g_app.sw - 8, body_h - 4, TH_GLASS_DARK, 70);

    for (int i = 0; i < vis; i++) {
        int idx = g_app.list_scroll + i;
        if (idx >= DEMO_ITEM_COUNT) break;
        int ry = top_y + 2 + i * row_h;
        bool sel = (idx == g_app.cursor);

        if (sel) {
            draw_glass_highlight_bar(4, ry, g_app.sw - 8, row_h, true);
        } else if (i > 0) {
            // Center-bright transparent divider line between rows
            draw_center_glow_hline(10, ry, g_app.sw - 20, TH_GLASS_HI, 75);
        }

        draw_glass_icon(18, ry + row_h / 2, row_h - 8, g_items[idx].icon_id, sel);

        int text_y = ry + (row_h - g_app.font_h) / 2;
        if (sel) {
            draw_ascii_text(32, text_y, g_items[idx].title, 255, 255, 255);
        } else {
            draw_ascii_text(32, text_y, g_items[idx].title, 215, 228, 240);
        }

        // Right-aligned muted metadata
        int sub_w = measure_ascii_width(g_items[idx].subtitle);
        if (g_app.sw > 160 && sub_w + 40 < g_app.sw - 32) {
            if (sel) draw_ascii_text(g_app.sw - sub_w - 14, text_y, g_items[idx].subtitle, 255, 235, 175);
            else     draw_ascii_text(g_app.sw - sub_w - 14, text_y, g_items[idx].subtitle, 140, 175, 200);
        }
    }

    // Center-bright scrollbar if needed
    if (DEMO_ITEM_COUNT > vis) {
        int sb_x = g_app.sw - 5;
        int sb_h = body_h - 8;
        draw_center_glow_vline(sb_x, top_y + 4, sb_h, TH_GLASS_HI, 60);
        int th_h = (vis * sb_h) / DEMO_ITEM_COUNT; if (th_h < 10) th_h = 10;
        int max_s = DEMO_ITEM_COUNT - vis;
        int ty = top_y + 4 + (max_s > 0 ? (g_app.list_scroll * (sb_h - th_h)) / max_s : 0);
        fill_alpha_rect(sb_x - 1, ty, 3, th_h, TH_GOLD_TOP, 185);
    }
}

static void render_square_grid_view(int top_y, int bot_y) {
    const int cols = 3, rows = 3;
    int pad_x = 8, pad_y = 6, gap = 6;
    int avail_w = g_app.sw - pad_x * 2 - gap * (cols - 1);
    int avail_h = (bot_y - top_y) - pad_y * 2 - gap * (rows - 1);

    // Keep tiles square!
    int tile_sz = avail_w / cols;
    if (tile_sz > avail_h / rows) tile_sz = avail_h / rows;
    if (tile_sz < 28) tile_sz = 28;

    int grid_w = tile_sz * cols + gap * (cols - 1);
    int grid_h = tile_sz * rows + gap * (rows - 1);
    int start_x = (g_app.sw - grid_w) / 2;
    int start_y = top_y + ((bot_y - top_y) - grid_h) / 2;

    for (int idx = 0; idx < DEMO_ITEM_COUNT; idx++) {
        int r = idx / cols, c = idx % cols;
        int tx = start_x + c * (tile_sz + gap);
        int ty = start_y + r * (tile_sz + gap);
        bool sel = (idx == g_app.cursor);

        if (sel) {
            draw_glass_highlight_bar(tx, ty, tile_sz, tile_sz, true);
        } else {
            draw_glass_panel(tx, ty, tile_sz, tile_sz, 78, true);
        }

        int icon_cy = ty + (tile_sz - g_app.font_h) / 2;
        draw_glass_icon(tx + tile_sz / 2, icon_cy, tile_sz / 3, g_items[idx].icon_id, sel);

        // Short label inside bottom of square tile
        char short_lbl[10];
        strncpy(short_lbl, g_items[idx].title, 8);
        short_lbl[8] = 0;
        int lw = measure_ascii_width(short_lbl);
        while (lw > tile_sz - 6 && strlen(short_lbl) > 1) {
            short_lbl[strlen(short_lbl) - 1] = 0;
            lw = measure_ascii_width(short_lbl);
        }
        int lx = tx + (tile_sz - lw) / 2;
        int ly = ty + tile_sz - g_app.font_h - 3;
        if (sel) draw_ascii_text(lx, ly, short_lbl, 255, 255, 255);
        else     draw_ascii_text(lx, ly, short_lbl, 200, 222, 238);
    }
}

static void render_lsk_popup() {
    // Dim the glassy scene behind the popup
    fill_alpha_rect(0, 0, g_app.sw, g_app.sh - g_app.footer_h, TH_GLASS_DARK, 130);

    int row_h = g_app.font_h + 6;
    if (row_h < 20) row_h = 20;
    int title_h = g_app.font_h + 10;
    int pw = g_app.sw - 28;
    if (pw < 100) pw = g_app.sw - 8;
    int ph = title_h + POPUP_OPT_COUNT * row_h + 12;
    int px = (g_app.sw - pw) / 2;
    int py = (g_app.sh - g_app.footer_h - ph) / 2;

    draw_glass_panel(px, py, pw, ph, 175, true);
    draw_ascii_text(px + 10, py + 5, "Options", 255, 235, 170);
    draw_center_glow_hline(px + 4, py + title_h, pw - 8, TH_GLASS_HI, 130);

    const char* opts[POPUP_OPT_COUNT] = {
        (g_app.view_mode == VIEW_LIST) ? "View: Square Grid" : "View: List",
        g_app.soft_gloss ? "Gloss: Soft" : "Gloss: Bright",
        "Reset Selection",
        "Exit Demo"
    };

    for (int i = 0; i < POPUP_OPT_COUNT; i++) {
        int ry = py + title_h + 4 + i * row_h;
        bool sel = (i == g_app.popup_cursor);
        if (sel) {
            draw_glass_highlight_bar(px + 4, ry, pw - 8, row_h, true);
            draw_ascii_text(px + 12, ry + (row_h - g_app.font_h) / 2, opts[i], 255, 255, 255);
        } else {
            if (i > 0) draw_center_glow_hline(px + 12, ry, pw - 24, TH_GLASS_HI, 55);
            draw_ascii_text(px + 12, ry + (row_h - g_app.font_h) / 2, opts[i], 210, 225, 240);
        }
    }
}

static void render_ui() {
    if (!g_app.fb) return;
    vm_graphic_active_layer(g_app.layer_hdl);
    vm_graphic_set_font(VM_SMALL_FONT);

    // 1. Dithered 16-bit diagonal gradient background
    draw_diagonal_glass_backdrop();

    // 2. Translucent Glassy Header
    draw_glass_panel(0, 0, g_app.sw, g_app.header_h, 135, true);
    const char* title = (g_app.view_mode == VIEW_LIST) ? "Glass Menu (List)" : "Glass Menu (Grid)";
    draw_ascii_text(8, (g_app.header_h - g_app.font_h) / 2, title, 240, 248, 255);

    char badge[16];
    sprintf(badge, "%d/%d", g_app.cursor + 1, DEMO_ITEM_COUNT);
    int bw = measure_ascii_width(badge);
    draw_ascii_text(g_app.sw - bw - 8, (g_app.header_h - g_app.font_h) / 2, badge, 255, 225, 145);

    // 3. Body (List or Square Grid)
    int body_top = g_app.header_h + 2;
    int body_bot = g_app.sh - g_app.footer_h - 2;
    if (g_app.view_mode == VIEW_LIST) render_list_view(body_top, body_bot);
    else                              render_square_grid_view(body_top, body_bot);

    // 4. Optional LSK Glass Popup
    if (g_app.lsk_open) render_lsk_popup();

    // 5. Translucent Glassy Softkey Bar (LSK / RSK)
    int fy = g_app.sh - g_app.footer_h;
    draw_glass_panel(0, fy, g_app.sw, g_app.footer_h, 150, true);
    const char* lsk = g_app.lsk_open ? "Select" : "Options";
    const char* rsk = g_app.lsk_open ? "Back"   : "Exit";
    int sy = fy + (g_app.footer_h - g_app.font_h) / 2;
    draw_ascii_text(10, sy, lsk, 255, 255, 255);
    draw_ascii_text(g_app.sw - measure_ascii_width(rsk) - 10, sy, rsk, 255, 255, 255);

    VMINT h = g_app.layer_hdl;
    vm_graphic_flush_layer(&h, 1);
}

// ============================================================================
// Actions, Input & Lifecycle
// ============================================================================
static void execute_popup_action(int idx) {
    switch (idx) {
        case 0: g_app.view_mode = (g_app.view_mode == VIEW_LIST) ? VIEW_GRID : VIEW_LIST; break;
        case 1: g_app.soft_gloss = !g_app.soft_gloss; break;
        case 2: g_app.cursor = 0; g_app.list_scroll = 0; break;
        case 3: vm_exit_app(); return;
    }
    g_app.lsk_open = false;
}

static void handle_key(VMINT event, VMINT keycode) {
    if (event != VM_KEY_EVENT_DOWN && event != VM_KEY_EVENT_REPEAT) return;

    if (g_app.lsk_open) {
        if (keycode == VM_KEY_UP)        g_app.popup_cursor = (g_app.popup_cursor + POPUP_OPT_COUNT - 1) % POPUP_OPT_COUNT;
        else if (keycode == VM_KEY_DOWN) g_app.popup_cursor = (g_app.popup_cursor + 1) % POPUP_OPT_COUNT;
        else if (keycode == VM_KEY_OK || keycode == VM_KEY_LEFT_SOFTKEY) execute_popup_action(g_app.popup_cursor);
        else if (keycode == VM_KEY_RIGHT_SOFTKEY || keycode == VM_KEY_BACK || keycode == VM_KEY_CLEAR) g_app.lsk_open = false;
        render_ui();
        return;
    }

    if (keycode == VM_KEY_LEFT_SOFTKEY) {
        g_app.lsk_open = true;
        g_app.popup_cursor = 0;
    } else if (keycode == VM_KEY_RIGHT_SOFTKEY || keycode == VM_KEY_BACK) {
        vm_exit_app();
        return;
    } else if (keycode == VM_KEY_OK) {
        // Quick toggle between List & Square Grid with OK as well
        g_app.view_mode = (g_app.view_mode == VIEW_LIST) ? VIEW_GRID : VIEW_LIST;
    } else if (g_app.view_mode == VIEW_LIST) {
        if (keycode == VM_KEY_UP)         g_app.cursor = (g_app.cursor + DEMO_ITEM_COUNT - 1) % DEMO_ITEM_COUNT;
        else if (keycode == VM_KEY_DOWN)  g_app.cursor = (g_app.cursor + 1) % DEMO_ITEM_COUNT;
        else if (keycode == VM_KEY_LEFT || keycode == VM_KEY_RIGHT) g_app.view_mode = VIEW_GRID;
    } else {
        if (keycode == VM_KEY_LEFT)       g_app.cursor = (g_app.cursor + DEMO_ITEM_COUNT - 1) % DEMO_ITEM_COUNT;
        else if (keycode == VM_KEY_RIGHT) g_app.cursor = (g_app.cursor + 1) % DEMO_ITEM_COUNT;
        else if (keycode == VM_KEY_UP)    g_app.cursor = (g_app.cursor + DEMO_ITEM_COUNT - 3) % DEMO_ITEM_COUNT;
        else if (keycode == VM_KEY_DOWN)  g_app.cursor = (g_app.cursor + 3) % DEMO_ITEM_COUNT;
    }
    render_ui();
}

static void handle_pen(VMINT event, VMINT x, VMINT y) {
    if (event != VM_PEN_EVENT_RELEASE) return;

    // Softkey bar tap
    if (y >= g_app.sh - g_app.footer_h) {
        handle_key(VM_KEY_EVENT_DOWN, (x < g_app.sw / 2) ? VM_KEY_LEFT_SOFTKEY : VM_KEY_RIGHT_SOFTKEY);
        return;
    }

    if (g_app.lsk_open) {
        int row_h = g_app.font_h + 6; if (row_h < 20) row_h = 20;
        int title_h = g_app.font_h + 10;
        int pw = g_app.sw - 28; if (pw < 100) pw = g_app.sw - 8;
        int ph = title_h + POPUP_OPT_COUNT * row_h + 12;
        int px = (g_app.sw - pw) / 2, py = (g_app.sh - g_app.footer_h - ph) / 2;

        if (x < px || x >= px + pw || y < py || y >= py + ph) {
            g_app.lsk_open = false;
        } else {
            int rt = py + title_h + 4;
            if (y >= rt && y < rt + POPUP_OPT_COUNT * row_h) {
                int tapped = (y - rt) / row_h;
                if (g_app.popup_cursor == tapped) execute_popup_action(tapped);
                else g_app.popup_cursor = tapped;
            }
        }
        render_ui();
        return;
    }

    int top_y = g_app.header_h + 2;
    int bot_y = g_app.sh - g_app.footer_h - 2;
    if (y < top_y) {
        g_app.view_mode = (g_app.view_mode == VIEW_LIST) ? VIEW_GRID : VIEW_LIST;
        render_ui();
        return;
    }

    if (g_app.view_mode == VIEW_LIST) {
        int row_h = g_app.font_h + 8; if (row_h < 22) row_h = 22;
        int tapped = g_app.list_scroll + (y - (top_y + 2)) / row_h;
        if (tapped >= 0 && tapped < DEMO_ITEM_COUNT) g_app.cursor = tapped;
    } else {
        int pad_x = 8, pad_y = 6, gap = 6;
        int avail_w = g_app.sw - pad_x * 2 - gap * 2;
        int avail_h = (bot_y - top_y) - pad_y * 2 - gap * 2;
        int tile_sz = avail_w / 3;
        if (tile_sz > avail_h / 3) tile_sz = avail_h / 3;
        if (tile_sz < 28) tile_sz = 28;
        int grid_w = tile_sz * 3 + gap * 2, grid_h = tile_sz * 3 + gap * 2;
        int sx = (g_app.sw - grid_w) / 2, sy = top_y + ((bot_y - top_y) - grid_h) / 2;
        int c = (x - sx) / (tile_sz + gap), r = (y - sy) / (tile_sz + gap);
        if (x >= sx && y >= sy && c >= 0 && c < 3 && r >= 0 && r < 3) {
            g_app.cursor = r * 3 + c;
        }
    }
    render_ui();
}

static void handle_sysevt(VMINT message, VMINT param) {
    switch (message) {
        case VM_MSG_CREATE: {
            memset(&g_app, 0, sizeof(g_app));
            g_app.sw = vm_graphic_get_screen_width();
            g_app.sh = vm_graphic_get_screen_height();

            vm_graphic_set_font(VM_SMALL_FONT);
            int fh = vm_graphic_get_character_height();
            g_app.font_h = (fh > 0) ? fh : 14;
            VMWCHAR w_ref[8]; ascii_to_ucs2(w_ref, 8, "AgHp|");
            VMINT fb_base = vm_graphic_get_string_baseline(w_ref);
            g_app.font_base = (fb_base > 0) ? (int)fb_base : ((g_app.font_h * 4) / 5);

            g_app.header_h = g_app.font_h + 8;
            g_app.footer_h = g_app.font_h + 8;
            g_app.view_mode = VIEW_LIST;

            g_app.layer_hdl = vm_graphic_create_layer(0, 0, g_app.sw, g_app.sh, VM_NO_TRANS_COLOR);
            if (g_app.layer_hdl >= 0) {
                vm_graphic_active_layer(g_app.layer_hdl);
                g_app.fb = (VMUINT16*)vm_graphic_get_layer_buffer(g_app.layer_hdl);
            }
            render_ui();
            break;
        }
        case VM_MSG_ACTIVE:
            if (g_app.layer_hdl >= 0) {
                vm_graphic_active_layer(g_app.layer_hdl);
                g_app.fb = (VMUINT16*)vm_graphic_get_layer_buffer(g_app.layer_hdl);
            }
            render_ui();
            break;
        case VM_MSG_PAINT:
            render_ui();
            break;
        case VM_MSG_QUIT:
            if (g_app.layer_hdl >= 0) {
                vm_graphic_delete_layer(g_app.layer_hdl);
                g_app.layer_hdl = -1;
                g_app.fb = NULL;
            }
            break;
    }
}

void vm_main(void) {
    vm_reg_sysevt_callback(handle_sysevt);
    vm_reg_keyboard_callback(handle_key);
    vm_reg_pen_callback(handle_pen);
}
