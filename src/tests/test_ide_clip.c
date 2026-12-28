#include "../ide/gcl_ide_internal.h"
#undef BeginScissorMode
#undef EndScissorMode
#include <stdio.h>

static Rectangle last_clip;
static int ended;
void BeginScissorMode(int x, int y, int width, int height) {
    last_clip = (Rectangle){x, y, width, height};
}
void EndScissorMode(void) { ended++; }
bool CheckCollisionPointRec(Vector2 p, Rectangle r) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}
#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "clip check failed at line %d\n", __LINE__); return 1; \
} } while (0)
int main(void) {
    ui_clip_begin(10, 20, 100, 80);
    CHECK(last_clip.x == 10 && last_clip.width == 100);
    ui_clip_begin(0, 30, 50, 100);
    CHECK(last_clip.x == 10 && last_clip.y == 30 && last_clip.width == 40 && last_clip.height == 70);
    CHECK(ui_clip_contains((Vector2){20, 40}));
    CHECK(!ui_clip_contains((Vector2){80, 40}));
    ui_clip_end();
    CHECK(last_clip.x == 10 && last_clip.y == 20 && last_clip.width == 100 && ended == 0);
    ui_clip_begin(200, 200, 5, 5);
    CHECK(last_clip.width == 0 && !ui_clip_contains((Vector2){20, 40}));
    ui_clip_end();
    ui_clip_end();
    CHECK(ended == 1 && ui_clip_contains((Vector2){500, 500}));
    return 0;
}
