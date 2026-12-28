#include "../Modules/gcl_ui_layout.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    if (!gcl_ui_valid_name("main_menu") || gcl_ui_valid_name("../bad") ||
        gcl_ui_valid_name("Raygui") || gcl_ui_valid_name("2bad")) return 1;
    GclUiLayout layout = {0}, loaded = {0};
    layout.count = 3;
    layout.elements[0] = (GclUiElement){GCL_UI_PANEL, "Panel", "Menu", 10, 10, 300, 180, -1};
    layout.elements[1] = (GclUiElement){GCL_UI_LABEL, "Title", "A \"quoted\" label", 20, 35, 120, 30, 0};
    layout.elements[2] = (GclUiElement){GCL_UI_BUTTON, "Play", "Play", 20, 70, 100, 30, 0};
    char message[512];
    if (!gcl_ui_save(argv[1], "main_menu", &layout, message, sizeof(message)) ||
        !gcl_ui_load(argv[1], "main_menu", &loaded, message, sizeof(message))) {
        fprintf(stderr, "%s\n", message);
        return 1;
    }
    if (loaded.count != 3 || loaded.elements[2].parent != 0 ||
        strcmp(loaded.elements[1].text, layout.elements[1].text)) return 1;
    return 0;
}
