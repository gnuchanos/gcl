#ifndef GCL_UI_FONT_H
#define GCL_UI_FONT_H

/* Common Latin UI glyphs, Turkish letters, punctuation and directional arrows.
   Raylib only packs glyphs named here; relying on its small default ASCII table
   silently turns Turkish text and arrow glyphs into missing-glyph boxes. */
static int *gcl_ui_font_codepoints(int *count) {
    static int points[400];
    static int initialized = 0;
    static int point_count = 0;
    int cp;
    if (!initialized) {
        for (cp = 32; cp <= 126; ++cp) points[point_count++] = cp;
        for (cp = 160; cp <= 383; ++cp) points[point_count++] = cp;
        for (cp = 0x2000; cp <= 0x2027; ++cp) points[point_count++] = cp;
        points[point_count++] = 0x20AC; /* euro */
        points[point_count++] = 0x2190; /* left arrow */
        points[point_count++] = 0x2191; /* up arrow */
        points[point_count++] = 0x2192; /* right arrow */
        points[point_count++] = 0x2193; /* down arrow */
        points[point_count++] = 0x2194; /* left-right arrow */
        points[point_count++] = 0x21B5; /* return arrow */
        points[point_count++] = 0x2212; /* mathematical minus */
        points[point_count++] = 0x2713; /* check mark */
        initialized = 1;
    }
    if (count) *count = point_count;
    return points;
}

#endif
