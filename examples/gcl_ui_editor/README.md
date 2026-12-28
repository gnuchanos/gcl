# GCL UI editor

Open the example project with a graphics-enabled GCL installation.

~~~sh
gcl -ui_editor examples/gcl_ui_editor
gcl -run examples/gcl_ui_editor/main.gcsf
~~~

The project path defaults to the current directory when omitted. The editor
provides a canvas, scene tree and inspector. Add panels, labels and buttons
from the left side. Select a panel before adding a control to put it under
that panel in the tree. Select UI root to add a top-level control. Drag a
control to move it, or drag its lower-right handle to resize it. The
inspector also edits the name, text, position and size. Save with the button
or Ctrl+S. Load opens an existing editor-generated layout by its UI name.

The default name is ui. Saving writes include/ui.gcsf under the project.
Changing the UI name changes both the file name and the native import.
Existing files without the editor marker are left untouched.

~~~c
#native <ui>

// Inside the Raylib drawing frame
int action = ui.ui.start();
ui.ui.end();
~~~

The first ui is the chosen module name. For example, main_menu produces
include/main_menu.gcsf and is called with main_menu.ui.start().
The start call draws the controls and returns the action ID of a clicked
button, or zero if none was clicked. IDs are one-based scene-tree insertion
indices and may change after deleting controls. The inspector shows each
button's current ID. End is currently a no-op reserved for the UI API.

The generated module uses Raygui. Initialize Raylib and call start between
Raylib.BeginDrawing() and Raylib.EndDrawing() each frame. The example
contains a complete drawing loop. The editor runs on desktop builds with
GCL_GRAPHICS enabled.
