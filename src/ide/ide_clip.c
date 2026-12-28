#include "gcl_ide_internal.h"

/* Raylib scissor mode is not nestable. Restore the parent clip after each
   widget so a textbox or tab cannot disable its scroll viewport's clip. */
#undef BeginScissorMode
#undef EndScissorMode
#define UI_CLIP_DEPTH 64
static Rectangle clips[UI_CLIP_DEPTH];
static int depth, overflow;

static Rectangle intersect_rect(Rectangle a, Rectangle b) {
    float x = fmaxf(a.x, b.x), y = fmaxf(a.y, b.y);
    float right = fminf(a.x + a.width, b.x + b.width);
    float bottom = fminf(a.y + a.height, b.y + b.height);
    return (Rectangle){x, y, fmaxf(0, right - x), fmaxf(0, bottom - y)};
}

static void apply_clip(Rectangle r) {
    BeginScissorMode((int)r.x, (int)r.y, (int)r.width, (int)r.height);
}

void ui_clip_begin(int x, int y, int width, int height) {
    Rectangle r = {(float)x, (float)y, fmaxf(0, width), fmaxf(0, height)};
    if (depth >= UI_CLIP_DEPTH) { overflow++; return; }
    if (depth) r = intersect_rect(clips[depth - 1], r);
    clips[depth++] = r;
    apply_clip(r);
}
void ui_clip_end(void) {
    if (overflow) { overflow--; return; }
    if (!depth) return;
    depth--;
    if (depth) apply_clip(clips[depth - 1]);
    else EndScissorMode();
}
int ui_clip_contains(Vector2 p) {
    return !depth || CheckCollisionPointRec(p, clips[depth - 1]);
}
