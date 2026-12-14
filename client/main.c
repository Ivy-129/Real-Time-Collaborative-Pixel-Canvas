#include "raylib.h"
#include "network.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE = CANVAS_SIDE, CELL = 7, LEFT = 28, TOP = 82, SIDE = SIZE * CELL };
enum Tool { PENCIL, ERASER, PICKER };
static uint8_t pixels[SIZE][SIZE];
static const unsigned colors[] = {
    0xFFFFFFFF, 0x000000FF, 0xFF4757FF, 0xFFA502FF,
    0xFFDD59FF, 0x2ED573FF, 0x1E90FFFF, 0xA55EEAFF
};
static const char *names[] = {"White","Black","Red","Orange","Yellow","Green","Blue","Purple"};
static Font font, bold;
static const Color ink = {68,35,20,255}, muted = {116,72,43,255};
static const Color accent = {153,68,20,255}, panel = {255,239,211,255};

static void paint(int x, int y, uint8_t color, bool offline)
{
    if (offline) pixels[y][x] = color;
    else network_paint(x, y, color);
}

static Font ui_font(bool heavy)
{
    const char *file = heavy ? "/mnt/c/Windows/Fonts/segoeuib.ttf" : "/mnt/c/Windows/Fonts/segoeui.ttf";
    if (!FileExists(file))
        file = heavy ? "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
                     : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    if (!FileExists(file)) return GetFontDefault();
    Font result = LoadFontEx(file, 42, NULL, 0);
    SetTextureFilter(result.texture, TEXTURE_FILTER_BILINEAR);
    return result;
}

static void label(const char *s, int x, int y, int size, Color color, bool heavy)
{
    DrawTextEx(heavy ? bold : font, s, (Vector2){x,y}, size, 0, color);
}

static void rect(int x, int y, int w, int h, Color color)
{
    DrawRectangleRounded((Rectangle){x,y,w,h}, 0.25f, 8, color);
}

static bool hover(int x, int y, int w, int h)
{
    return CheckCollisionPointRec(GetMousePosition(), (Rectangle){x,y,w,h});
}

// Interpolate between input samples so fast drags leave a continuous stroke.
static void stroke(int x, int y, int tx, int ty, uint8_t color, bool offline)
{
    int dx = abs(tx-x), dy = abs(ty-y);
    int steps = dx > dy ? dx : dy;
    for (int i = 1; i <= steps; ++i)
        paint(x + (tx-x)*i/steps, y + (ty-y)*i/steps, color, offline);
}

static void draw_board(bool grid)
{
    DrawRectangle(LEFT, TOP, SIDE, SIDE, WHITE);
    for (int y = 0; y < SIZE; ++y)
        for (int x = 0; x < SIZE; ++x)
            if (pixels[y][x])
                DrawRectangle(LEFT+x*CELL, TOP+y*CELL, CELL, CELL, GetColor(colors[pixels[y][x]]));
    if (grid) {
        for (int i = 1; i < SIZE; ++i) {
            Color line = Fade(GetColor(0x80552EFF), i%10 ? 0.09f : 0.18f);
            DrawRectangle(LEFT+i*CELL, TOP, 1, SIDE, line);
            DrawRectangle(LEFT, TOP+i*CELL, SIDE, 1, line);
        }
    }
}

int main(int argc, char **argv)
{
    const bool offline = argc == 2 && strcmp(argv[1], "--offline") == 0;
    const char *ip = argc > 1 ? argv[1] : "127.0.0.1";
    char *end = NULL;
    const long port = argc > 2 ? strtol(argv[2], &end, 10) : 8888;
    struct in_addr address;
    if (!offline && (argc > 3 || inet_pton(AF_INET, ip, &address) != 1 ||
        port < 1 || port > 65535 || (end && *end))) {
        fprintf(stderr, "Usage: %s [IPv4 [port]] | --offline\n", argv[0]);
        return 1;
    }
    if (!offline && !network_start(ip, port)) {
        fprintf(stderr, "Could not start the network thread\n");
        return 1;
    }
    SetConfigFlags(FLAG_WINDOW_UNDECORATED | FLAG_WINDOW_TRANSPARENT);
    InitWindow(1024, 834, "Pixel Canvas");
    bool dragging = false;
    Vector2 grab = {0};
    SetTargetFPS(60);
    font = ui_font(false);
    bold = ui_font(true);
    const char *tools[] = {"Pencil", "Eraser", "Eyedropper"};
    const int keys[] = {KEY_P, KEY_E, KEY_I};
    int selected = 6, last_x = -1, last_y = -1;
    enum Tool tool = PENCIL;
    bool grid = true;
    while (!WindowShouldClose()) {
        const char *notice = NULL;
        enum Connection status = offline ? OFFLINE : network_snapshot(pixels, &notice);
        const char *status_text[] = {"Offline mode", "Connecting", "Connected", "Reconnecting"};
        const unsigned status_colors[] = {0xC6691FFF, 0xC6691FFF, 0x3B784AFF, 0xAF5427FF};
        bool can_draw = offline || status == CONNECTED;
        bool click = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
        bool inside = hover(LEFT, TOP, SIDE, SIDE);
        int x = (GetMouseX()-LEFT)/CELL, y = (GetMouseY()-TOP)/CELL;
        bool minimize = hover(916, 22, 36, 34);
        bool close = hover(960, 22, 36, 34);
        if (click && close) break;
        if (click && minimize) MinimizeWindow();
        if (click && hover(0, 0, 916, 72)) {
            dragging = true;
            grab = GetMousePosition();
        }
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) dragging = false;
        if (dragging) {
            Vector2 pos = GetWindowPosition();
            SetWindowPosition(pos.x + GetMouseX() - grab.x, pos.y + GetMouseY() - grab.y);
        }
        bool hand = minimize || close;
        for (int i = 0; i < 8; ++i) {
            bool over = hover(770+i%4*56, 150+i/4*56, 46, 46);
            hand |= over;
            if ((click && over) || IsKeyPressed(KEY_ONE+i)) {
                selected = i;
                tool = PENCIL;
            }
        }
        for (int i = 0; i < 3; ++i) {
            bool over = hover(768, 412+i*54, 208, 46);
            hand |= over;
            if ((click && over) || IsKeyPressed(keys[i])) tool = (enum Tool)i;
        }
        bool over_grid = hover(768, 620, 208, 44);
        if ((click && over_grid) || IsKeyPressed(KEY_G)) grid = !grid;
        SetMouseCursor(inside ? MOUSE_CURSOR_CROSSHAIR :
                       (hand || over_grid) ? MOUSE_CURSOR_POINTING_HAND : MOUSE_CURSOR_DEFAULT);
        if (inside && (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) || (click && tool == PICKER))) {
            selected = pixels[y][x];
            tool = PENCIL;
            last_x = -1;
        } else if (inside && can_draw && tool != PICKER &&
                   (click || (last_x >= 0 && IsMouseButtonDown(MOUSE_BUTTON_LEFT)))) {
            uint8_t color = tool == ERASER ? 0 : selected;
            if (click) paint(x, y, color, offline);
            else stroke(last_x, last_y, x, y, color, offline);
            last_x = x;
            last_y = y;
        } else {
            last_x = -1;
        }

        BeginDrawing();
        ClearBackground(BLANK);
        Rectangle window = {0, 0, GetScreenWidth(), GetScreenHeight()};
        const float radius = 32;
        DrawRectangleRounded(window, 2 * radius / window.height, 24, GetColor(0xDFAC76FF));
        for (int i = 0; i < 9; ++i)
            if (i != 4) DrawRectangle(28+i%3*11, 24+i/3*11, 9, 9, i%2 ? accent : GetColor(0x613119FF));
        label("Pixel Canvas", 74, 21, 29, ink, true);
        rect(764, 22, 135, 34, panel);
        DrawCircle(784, 39, 4, GetColor(status_colors[status]));
        label(status_text[status], 798, 29, 16, ink, false);
        if (minimize) DrawCircle(934, 39, 17, panel);
        if (close) DrawCircle(978, 39, 17, panel);
        DrawRectangle(927, 39, 14, 2, ink);
        DrawLineEx((Vector2){972,33}, (Vector2){984,45}, 2, ink);
        DrawLineEx((Vector2){972,45}, (Vector2){984,33}, 2, ink);
        draw_board(grid);
        if (inside) {
            DrawRectangleLines(LEFT+x*CELL, TOP+y*CELL, CELL, CELL, accent);
        }
        rect(748, 82, 248, 266, panel);
        label("Palette", 768, 100, 22, ink, true);
        label("1 - 8", 937, 105, 15, muted, false);
        for (int i = 0; i < 8; ++i) {
            int sx = 770+i%4*56, sy = 150+i/4*56;
            if (selected == i || hover(sx, sy, 46, 46)) {
                rect(sx-4, sy-4, 54, 54, selected == i ? accent : muted);
                rect(sx-2, sy-2, 50, 50, panel);
            }
            rect(sx, sy, 46, 46, GetColor(colors[i]));
        }
        DrawLine(768, 274, 976, 274, GetColor(0xDFB88CFF));
        rect(769, 295, 30, 30, GetColor(colors[selected]));
        label(names[selected], 809, 298, 18, ink, true);
        label(TextFormat("#%06X", colors[selected]>>8), 898, 300, 16, muted, false);
        rect(748, 364, 248, 218, panel);
        label("Tools", 768, 377, 22, ink, true);
        for (int i = 0; i < 3; ++i) {
            int ty = 412+i*54;
            bool active = tool == (enum Tool)i;
            Color fg = active ? panel : ink;
            rect(768, ty, 208, 46, GetColor(active ? 0x994414FF :
                 hover(768,ty,208,46) ? 0xEFBE85FF : 0xF7DAB4FF));
            if (i == PENCIL) {
                DrawLineEx((Vector2){786,ty+29},(Vector2){799,ty+16},5,fg);
                DrawRectangle(782,ty+31,3,3,fg);
            } else if (i == ERASER) {
                DrawRectanglePro((Rectangle){791,ty+23,12,19},(Vector2){6,9},40,fg);
                DrawLine(783,ty+34,802,ty+34,fg);
            } else {
                DrawCircleLines(791,ty+23,8,fg);
                DrawCircle(791,ty+23,3,fg);
            }
            label(tools[i], 815, ty+11, 18, fg, true);
            label(TextFormat("%c",keys[i]), 948, ty+13, 16, active ? panel : muted, false);
        }
        rect(748, 598, 248, 184, panel);
        label("Grid", 768, 630, 18, ink, true);
        label("G", 889, 631, 16, muted, false);
        rect(926, 630, 48, 24, grid ? accent : muted);
        DrawCircle(grid ? 962 : 938,642,8,panel);
        DrawLine(768, 681, 976, 681, GetColor(0xDFB88CFF));
        label("Position",768,702,16,muted,false);
        label(inside ? TextFormat("X  %02d      Y  %02d",x,y) : "X  --      Y  --",768,730,22,ink,true);
        label("100 x 100 px",28,797,16,ink,true);
        const char *hint = can_draw ? "Left drag to draw     /     Right click to pick a color"
                                   : "Drawing paused until the canvas is synced";
        label(notice ? notice : hint,175,797,16,ink,false);
        label("Esc   Exit",923,797,16,ink,false);
        EndDrawing();
    }
    UnloadFont(font);
    UnloadFont(bold);
    CloseWindow();
    if (!offline) network_stop();
    return 0;
}
