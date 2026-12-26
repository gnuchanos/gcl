/* CPU-only checks for voxel coordinates and save/load transactions. */
#include "../Modules/gcl_voxel.c"
#include <assert.h>

int main(int argc, char **argv) {
    assert(argc == 2);
    assert(biome(INT_MAX, INT_MIN) >= 0 && biome(INT_MAX, INT_MIN) < 5);
    const char *bad[] = {"999999999999999999999", "0"};
    assert(fn_ensure(2, bad) == 0);
    edits[0] = (VxEdit){12, 3, -5, 4};
    edit_count = 1;
    const char *save[] = {argv[1], "1", "2", "3", "0", "0", "0", "0", "0", "0", "0"};
    const char *load[] = {argv[1]};
    assert(fn_saveworld(11, save) == 1);
    load_chunk(0, 0);
    set_raw(1, 60, 1, 14);
    assert(id_at(1, 60, 1) == 14);
    edit_count = 0;
    assert(fn_loadworld(1, load) == 1);
    assert(id_at(1, 60, 1) != 14);
    assert(edit_count == 1 && edits[0].x == 12 && saved_y == 2);
    FILE *f = fopen(argv[1], "wb");
    assert(f);
    assert(fwrite("GCLINDV3", 1, 8, f) == 8);
    assert(fclose(f) == 0);
    assert(fn_loadworld(1, load) == 0);
    assert(edit_count == 1 && edits[0].x == 12 && saved_y == 2);
    remove(argv[1]);
    return 0;
}
