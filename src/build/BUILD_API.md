GCL platform export

GCL exports interpreted projects with platform specific export templates.
A template is a complete GCL runtime built for one target platform and
architecture. It contains gcl (or gcl.exe) and the target's Library modules.
The export API bundles the project with those modules and copies the target
runtime executable into the output folder.

Project presets
---------------

Place export_presets.cfg next to project.gcdata:

    [preset.linux-x86_64]
    platform=linux
    architecture=x86_64
    template=linux-x86_64
    output=.gcl_exports/linux-x86_64

    [preset.windows-x86_64]
    platform=windows
    architecture=x86_64
    template=windows-x86_64
    output=.gcl_exports/windows-x86_64

    [preset.browser-wasm32]
    platform=browser
    architecture=wasm32
    template=browser-wasm32
    output=.gcl_exports/browser-wasm32

The template field selects a directory below the template root. Each template
directory contains the target executable and Library directory.

Build a target template
-----------------------

Build GCL with a CMake toolchain for the target:

    cmake -S . -B build/linux-x86_64 -DCMAKE_TOOLCHAIN_FILE=toolchains/linux-x86_64.cmake
    cmake --build build/linux-x86_64 --parallel
    cmake --install build/linux-x86_64 --prefix templates/linux-x86_64

Repeat with a matching toolchain and template name for every platform and
architecture. CMake installs gcl and native modules into the template layout.

For browser builds, install Emscripten and configure the WebAssembly Raylib
backend. The browser runtime uses asyncify so a normal GCL Raylib window loop
can yield to browser events:

    emcmake cmake -S . -B build/browser-wasm32 -DGCL_GRAPHICS=ON -DGCL_BOX3D=OFF -DGCL_DEPS=_temp/gnuLinux
    cmake --build build/browser-wasm32 --parallel
    cmake --install build/browser-wasm32 --prefix templates/browser-wasm32

The browser template contains index.html, gcl.js, gcl.wasm and
Library/browser-modules.txt. Browser modules are linked into gcl.wasm. Its HTML
page loads the exported gcBundle into the WebAssembly virtual filesystem before
starting GCL. Serve the exported directory over HTTP(S), since browser fetch
does not load the bundle from file:// URLs.

Validate a staged template before packaging it:

    gcl -validate-template templates/linux-x86_64 linux x86_64
    gcl -validate-template templates/windows-x86_64 windows x86_64
    gcl -validate-template templates/browser-wasm32 browser wasm32

Set GCL_EXPORT_TEMPLATES_DIR to the parent folder containing the templates,
or pass --templates to the command.

Export
------

    gcl -export project --list-presets
    gcl -export project --preset linux-x86_64 --templates templates
    gcl -export project --preset browser-wasm32 --templates templates

An export contains the target executable and project_name.gcBundle. Script
sources remain shared between platforms. Native modules come from the selected
template. Windows exports also include the MinGW runtime DLLs supplied by
the template. Export files are staged before replacing existing output.
If replacement fails, the exporter attempts to restore the previous files.
Packaging stops with an error if a required source file cannot be read.

The public C API is declared in gcl_build.h:

    GclExportRequest request = {
        "projects/MyGame",
        "linux-x86_64",
        "templates",
        NULL
    };
    char error[512];
    if (gcl_export_project(&request, error, sizeof(error)) != 0) {
        fprintf(stderr, "%s\n", error);
    }
