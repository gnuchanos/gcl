# GCL

GCL is a C-like interpreted language with native modules, an integrated editor,
and project bundling. Programs use the `.gcsf` extension.

# 1. GCL + Raylib

Raylib is the whole reason GCL exists in its current form. The IDE is a raylib
program, and the graphics modules are built on top of it. The Linux build uses
GLFW with X11 and OpenGL development libraries. The Windows build uses the
Windows toolchain and window backend.

Pull it in with:

```
#native <Raylib>
```

and then call everything with the `Raylib.` prefix. The prefix is not optional.
`InitWindow(...)` on its own resolves to nothing and the run stops with "unknown
member". `Raylib.InitWindow(...)` is the call.

```
Raylib.InitWindow(1024, 768, "GCL Project");
while (!Raylib.WindowShouldClose()) {
    Raylib.BeginDrawing();
    Raylib.ClearBackground(Raylib.BLUE);
    Raylib.DrawText("hello", 20, 20, 24, Raylib.WHITE);
    Raylib.EndDrawing();
}
Raylib.CloseWindow();
```

The module is large — on the order of a thousand members covering window and
core, cursor, drawing modes, input, 2D shapes, textures and images, text and
fonts, 3D models, audio, and the colour helpers. There are three conventions you
have to know before any of it makes sense.

## Colours are one packed number

A colour is a single 32-bit integer laid out as `R | G<<8 | B<<16 | A<<24`, and
it travels through the module as one `double`. You do not build a struct. You
either use a constant —

```
Raylib.RED   Raylib.WHITE   Raylib.BLUE   Raylib.RAYWHITE   ...
```

— build one with `Raylib.Color(r, g, b, a)`, or adjust an existing one with
`Raylib.Fade`, `Raylib.ColorAlpha`, `Raylib.ColorBrightness` and friends. All of
them give you back the same packed number, and anything that wants a colour
takes it directly.

## Structs flatten into plain numbers

`Rectangle` is four numbers, `Vector2` is two, `Vector3` is three, `Color` is
the one packed number. So `Raylib.DrawRectangleRec` is really called as
`(x, y, w, h, color)`. If you have a real struct variable it expands on its own:

```
Raylib.Rectangle r = { 10, 10, 100, 50 };
Raylib.DrawRectangleRec(r, Raylib.RED);
```

Nested structs flatten recursively. `&r` does the same thing — the unary `&`
here means "unroll this struct", not "take an address"; there is no pointer
involved.

**Field order is argument order.** If you change the order of the fields in a
raylib struct on the C side, the native side breaks. That is the contract.

## Return values: handles and `Last*` accessors

The module ABI carries only a `double`, so anything that returns a struct (a
texture, a mesh, a camera matrix, a collision result) either comes back as a
numeric **handle** you pass to the matching draw or unload call, or it stashes
the value in an internal slot you read with a `Last*` accessor. Strings work the
same way.

```
Raylib.MeasureTextEx(font, "score", 20, 1);   // fills the Vector2 slot
float w = Raylib.LastV2X();
float h = Raylib.LastV2Y();

Raylib.GetClipboardText();                     // fills the string slot
int n = Raylib.LastStringLen();
for (int i = 0; i < n; i++) {
    int ch = Raylib.LastStringByte(i);         // byte by byte, UTF-8
}
```

The accessor groups, by what the call returns:

| Returned | Read it with |
| --- | --- |
| int | `LastInt()` |
| Vector2 / Vector3 / Vector4 | `LastV2X/Y`, `LastV3X/Y/Z`, `LastV4X/Y/Z/W` |
| Rectangle | `LastRectX/Y/W/H` |
| Ray | `LastRayX/Y/Z`, `LastRayDirX/Y/Z` |
| RayCollision | `LastRayColHit/Distance`, `LastRayColPX/PY/PZ`, `LastRayColNX/NY/NZ` |
| BoundingBox | `LastBoxMinX/Y/Z`, `LastBoxMaxX/Y/Z` |
| NPatchInfo | `LastNPatchX/Y/W/H`, `LastNPatchLeft/Top/Right/Bottom/Layout` |
| GlyphInfo | `LastGlyphValue/OffsetX/OffsetY/AdvanceX`, `LastGlyphImgWidth/ImgHeight` |
| Camera / Camera2D | `LastCamPosX/Y/Z`, `LastCamTargetX/Y/Z`, `LastCamUpX/Y/Z`, `LastCamFovy/Projection`, `LastCam2DOffsetX/Y`, `LastCam2DTargetX/Y`, `LastCam2DRotation/Zoom` |
| Quaternion / Transform | `LastQuatX/Y/Z/W`, `LastTransformTX/TY/TZ`, `LastTransformRX/RY/RZ`, `LastTransformSX/SY/SZ` |
| Matrix | `LastMatrix(i)`, i is 0..15 |
| string | `LastStringLen()`, `LastStringByte(i)` |

Booleans and result codes need no conversion; they arrive as `0` or `1`, so
`int hit = Raylib.CheckCollisionPointRec(mouse, box);` works directly.

## The wrapper modules

Raylib alone gives you drawing primitives. The interesting stuff is in the
modules built on top of it. See `examples/fps_example/` for the FPS range.
Each module is loaded with its own `#native` directive.

### `RaylibFPS` — first-person camera and movement

```
#native <RaylibFPS>

RaylibFPS.FPS PLAYER;
Raylib.Camera3D CurrentCamera = PLAYER.Camera;
PLAYER.CameraFOV = 90;
PLAYER.CameraSpeed     = 1.0f;   // how fast the VIEW turns (mouse)
PLAYER.CameraMoveSpeed = 1.0f;   // how fast you WALK (WASD)
PLAYER.Position = { 0, 5, 0 };
PLAYER.Height = 1.8f;

// in the loop:
PLAYER.Move();
PLAYER.Look();
```

`CameraSpeed` and `CameraMoveSpeed` are two separate multipliers on purpose —
one is the look speed, the other the walk speed. Both default to 1.0 (the
documented speed); a value of 0 or negative falls back to the default, because a
mouse that does not turn and a player that does not move are bugs, not settings.

### `RaylibSimpleMesh` — models and terrain from OBJ

```
#native <RaylibSimpleMesh>

RaylibSimpleMesh.Terrain Terrain = RaylibSimpleMesh.TerrainLoad("terrain.obj");
Terrain.Material.Texture = Raylib.LoadTexture("terrain.png");
Terrain.Material.Color   = Raylib.WHITE;

RaylibSimpleMesh.Mesh CUBE = RaylibSimpleMesh.LoadObj("cube.obj");
CUBE.Position = { 0, 0, 0 };
CUBE.Rotate.y = 45;                    // degrees
CUBE.Material.Texture = Raylib.LoadTexture("box.png");
```

Unload with `RaylibSimpleMesh.TerrainUnload("terrain.obj")` and
`RaylibSimpleMesh.UnloadObj(CUBE)`.

### `RaylibSimpleCollision` — walking on terrain, hitting a box

```
#native <RaylibSimpleCollision>

RaylibSimpleCollision.TerrainCollision(PLAYER, Terrain);   // terrain + ground
RaylibSimpleCollision.SimpleBoxCollision(PLAYER, CUBE);    // capsule vs box
```

The player is treated as a capsule `Player.Height` long and 0.3 wide.
`SimpleBoxCollision` resolves against the box's **triangles**, with
`Position`/`Rotate`/`Scale` applied at the call — so a box you have rotated is
represented correctly. The collision functions do not move the player; they only
push a capsule that has ended up inside back out.

### `RaylibSimpleLight` — sun and point lights

```
#native <RaylibSimpleLight>

RaylibSimpleLight.SunLight SUN = RaylibSimpleLight.CreateSun(Raylib.WHITE);
SUN.Rotate = { 0, 0, 90 };

RaylibSimpleLight.PointLight light = RaylibSimpleLight.CreatePointLight(
    Raylib.RED, SUN, 5, 5, 0);      // colour, sun, x, y, z

// in the loop:
SUN.Update();
light.Update();
// inside BeginMode3D:
light.Draw();                        // a glowing cube
```

Use white for sunlight. A saturated sun colour multiplies the terrain texture
channel by channel, so a yellow sun (255,255,0) zeroes the blue channel and
turns every white texel yellow.

### `RaylibShader` — the lighting shader

```
#native <RaylibShader>

// Call after Raylib.InitWindow has opened the graphics context.
int glsl_ver = Raylib.GetGLSLVersion();
gcChar vs = "lighting.vs";
gcChar fs = "lighting.fs";
if (glsl_ver < 330) { vs = "lighting_gl2.vs"; fs = "lighting_gl2.fs"; }
RaylibShader.SimpleShader shader = RaylibShader.CreateSimpleShader(vs, fs, glsl_ver);

// in the loop, around the draws that should be lit:
Raylib.BeginShaderMode(shader);
    Terrain.Draw();
    CUBE.Draw();
Raylib.EndShaderMode();
```

The shader filenames above are examples. Supply compatible shader files in
the project assets or use explicit paths. GLSL 3.30 and 1.20 differ: 1.20 uses `attribute`/`varying`, `texture2D()` and `gl_FragColor`, none
of which 3.30 accepts. One file cannot speak both. `GetGLSLVersion()` returns
120 / 330 / 100 / 300, and you pick the variant to match what the context
really gave you. This matters on old Intel graphics (GMA X3100 and the like,
which top out at OpenGL 2.1): a hard-coded 330 shader does not compile there and
the scene draws nothing at all.

### `RaylibSkybox` — a sky drawn entirely in a fragment shader

```
#native <RaylibSkybox>

RaylibSkybox.Skybox sky = RaylibSkybox.CreateSimpleSkybox();
sky.DailyCycle = RaylibSkybox.night;
sky.cloudON = true;
sky.CloudSpeed = 0.05;

sky.Update();
sky.Draw();                          // no extra shader needed
```

The sky is a gradient with a sun or moon disc, banded clouds and stars, all
produced by one shader the module compiles at run time.

### `RaylibFOG` — distance fog

```
#native <RaylibFOG>

RaylibFOG.FOG fogy = RaylibFOG.CreateFog(Raylib.SKYBLUE, 0.25f, 10.0f, 45.0f, true, true);
// colour, density, start, end, enabled, height-fog
fogy.Mode = RaylibFOG.ExponentialSquared;
fogy.HeightFog = true;
fogy.Height = 30.0f;
fogy.Falloff = 0.5f;
```

The fog module writes uniforms to a compatible shader. It uses the selected
lighting shader when available and otherwise the most recently created simple
shader. Call `fogy.Update()` or `fogy.Draw()` to apply its settings, then draw
the terrain with that shader. The fragment shader must implement the fog
uniforms.

### `RaylibSimpleWater` — a water surface

```
#native <RaylibSimpleWater>

RaylibSimpleWater.Water water = RaylibSimpleWater.CreateSimpleWaterFromOBJ("water.obj");
water.WaveStrength = 0.2f;
water.WaveSpeed = 0.5f;
water.WaveScale = 0.6f;
water.Reflection = 1f;

water.Update();
// inside BeginMode3D / the shader:
water.Draw();
// after EndMode3D, still in the 2D pass:
water.DrawUnderwaterEffect();
```

The water module loads an OBJ and renders the surface and floor with its own
shader. Swimming state and thresholds are handled by `RaylibFPS`.
`DrawUnderwaterEffect` is a 2D overlay that only appears when the camera is below
the surface; it has to be called **after** `EndMode3D`, or it would take the 3D
perspective and slide around as you turn.

### `RaylibRender` — internal resolution

```
#native <RaylibRender>

RaylibRender.FullScreenRenderResolution(320, 180);
```

The scene is drawn at 320×180 and stretched to fill the existing game window.
`InitWindow` controls the window size; this call controls only the internal
render target, so the two resolutions can differ. Match their aspect ratios to
avoid distorting the view. The expensive part (terrain, lighting, water,
shading) still runs at the internal resolution, and compositing is one texture
draw.

---

# 2. Raygui

Raygui is the immediate-mode GUI on top of raylib. It ships its own `#native`,
and it works the same way as Raylib: `Raygui.` prefix, controls return a result
code, and out-parameters come back through `Last*` accessors.

```
#native <Raylib>
#native <Raygui>

Raylib.Rectangle bounds = { 10, 10, 200, 30 };
Raygui.GuiButton(bounds, "click me");

float value = 50;
Raygui.GuiSlider(bounds, "left", "right", value, 0, 100);
float changed = Raygui.LastFloat();       // the value the user dragged to
```

The controls are the ones you would expect — `GuiButton`, `GuiLabel`,
`GuiCheckBox`, `GuiSlider`, `GuiProgressBar`, `GuiSpinner`, `GuiComboBox`,
`GuiPanel`, `GuiWindowBox`, `GuiGroupBox`, `GuiLine`, `GuiScrollPanel`,
`GuiToggle`, `GuiToggleGroup`, `GuiDropdownBox`, `GuiValueBox`, `GuiTextBox`,
`GuiListView`, `GuiTabBar`, `GuiMessageBox`, `GuiColorPicker` and the rest. There
are around 85 of them. Styling goes through `Raygui.GuiSetStyle`,
`GuiLoadStyle`, `GuiSetFont`, `GuiSetAlpha` and so on.

The out-parameter slots are `LastInt`, `LastFloat`, `LastBool`, `LastV2X/Y`,
`LastV3X/Y/Z`, `LastColor`, `LastRectX/Y/W/H`, `LastFontBaseSize/GlyphCount/GlyphPadding`,
`LastStringLen/LastStringByte`.

---

# The GCL language

The rest of this file is the language. Source files use the `.gcsf` extension.

GCL is C with a few things bolted on: `gcChar` strings that carry their own
length, sized types whose width is in the name (`int8`, `float32`), a `printf`
that uses `{}`, and native modules pulled in with `#native`. The GCL runner walks
the AST produced by the lexer and parser. The separate C tooling is described
below. In the runner, numeric values use `double`, and declared numeric types
control conversion and clamping.

## Running it

```
gcl -ide [file]                 open the IDE (the default with no arguments)
gcl -run file.gcsf [args...]    run a script; extra args land in main(argc, argv)
run file.gcsf [args...]         same as gcl -run
gcl -test [file|directory]      analyze C sources on Linux
gcl -crun [file] [args...]      analyze and run C on Linux
gcl -cbuild [file] [-o path]    analyze and build C on Linux
gcl -help                       show all commands
gcl -export project --list-presets
gcl -export project --preset linux-x86_64 [--templates dir] [-o dir]
gcl -export project --preset browser-wasm32 [--templates dir] [-o dir]
gcl -build project.gcdata [-o dir]   build with the current runtime
gcl -new path [--raylib|--no-raylib]
```

Without `-debug` the runtime stays quiet — errors still go to stderr, the trace
output does not. If the executable finds a `.gcBundle` next to itself (the
output of `-build`), it runs the `main.gcsf` inside it instead of opening the
IDE.

## IDE command palette and documentation

Open the IDE with `gcl -ide` or pass a file with `gcl -ide file.gcsf`.
Press **Ctrl+R** to open the command palette. Type `doc` to see the
`doc GCL` suggestions.

Use the arrow keys to select a command. **Tab** completes the selected
command, **Enter** runs it and **Esc** closes the palette. Documentation opens
in a text tab. The palette also includes file, output, explorer and settings
commands. **F5** runs the current file.

The text reference live in `src/ide/docs/`. The build copies it to
`assets/docs/` beside the executable so the IDE can open them from any
working directory.

## Comments

```
// C comment
/* multi
   line */

# GCL comment (to end of line)

#|
    GCL block comment
    |#
```

The `#| ... |#` form exists because the preprocessor treats any line starting
with `#` as a directive, so the block comment needed its own marker to stay out
of that path. It can be indented.

## Preprocessor

Lines beginning with `#` are handled before the lexer sees them.

| Directive | What it does |
| --- | --- |
| `#include <x.gcsf>` / `#include "x.gcsf"` | pastes the file in, through the same preprocessor — **only when the `#if` branch it sits in is active**; an unresolvable include is fatal (exit 1) |
| `#define NAME` / `#define NAME value` | object-like macro |
| `#define F(a,b) ...` | function-like macro, arguments substituted |
| `#undef NAME` | removes a macro |
| `#if` / `#ifdef` / `#ifndef` / `#elif` / `#else` / `#endif` | conditional compilation |
| `#warning ...` | yellow line on stderr; compilation continues |
| `#error ...` | red line on stderr and **compilation stops** (exit 1, nothing runs) |
| `#debug ...` | blue line on stderr; compilation continues |
| `#native <Name>` | adds a module to the load list |
| `#extern <file.so>` | loads an external library |
| `#register <ret> <fn>(<params>);` | declares an external function signature |
| `#pragma commandline` | puts the program into terminal-app mode |
| `#pragma once` | in an included file: include it at most once per run |

`#include` means "paste here", not "link", so including the same header from two
files embeds its contents twice — that is C's behaviour and it is deliberate.
The search order is: the directory of the file being run, then `<project>/include`,
then `<project>/lib`. For an include-once guard, put `#pragma once` in the
**included** file.

`#error` stops the build, exactly like C: no statement runs, stdout stays empty
even for a `printf` before the directive, and the process exits 1. A `#error`
inside a false branch never fires, which is the point of guarding it with `#if`.
`#warning` and `#debug` are diagnostics only.

`#native` collects a module name and loads it at start. The lookup order is:
`<dir of gcl>/Library/<Name>.(so|dll)`, then `<script dir>/Library/...`, then
`Library/...` in the working directory, then `PATH`. A module only has to export
one symbol, `gcl_<lowercase-name>_get_functions`, returning an array of
`GclNativeEntry`. Every native function has the signature
`double f(int argc, const char **argv)`, and arguments arrive as **strings** —
parse numbers yourself. `Stdio.writeFile(file="a", text="b")` reaches the module
as `"a"` then `"b"`; the `file=` labels are cosmetic.

`#extern` and `#register` are how you call plain C functions, and the support is
**limited**. Types are matched with a rough string rule (`char`→string,
`int`/`float`/`long`→int, `double`→double) and the call is hand-written for a
short list of shapes: return `void` with 0–2 parameters (with special cases for
`(int,int)` and `(int,int,char*)`), return `int` with 0 or 1 int parameter,
return `double` with 1 double parameter. Anything else returns 0. It exists to
wire up raylib quickly; if you are writing a real module, use `#native`.

```
#extern <raylib.so>
#register void InitWindow(int width, int height, const char *title);
```

`#pragma commandline` re-launches the program in the OS terminal, so a `scanf`
does not block forever under the IDE (which launches children without a
console). It also sets `GCL_TERMINAL=1`.

## Types

The C types you expect are here: `char`, `short`, `int`, `long`, `float`,
`double`, `long int`, `long long int`, `long double`, `unsigned int`. On top of
those, GCL adds sized types with the width in the name:

```
int8 int16 int32 int64 int128
uint8 uint16 uint32 uint64 uint128
float16 float32 float64 float128
bool void
```

These are a hard-coded word list in the lexer, so you cannot use them as
identifiers. Numeric literals are C-like — decimal, hex, fractional and
scientific all work, and the `l`/`L`, `u`/`U`, `f`/`F` suffixes come after the
exponent.

`gcChar` is a real UTF-8 string: not a pointer, a value that carries its own
contents.

```
gcChar text = "a rather long line of text";
```

### Overflow

Every value is a `double` at run time, clamped to the declared type on
assignment:

```
int8 a = 300;          // 44
uint8 b = -1;          // 255
bool c = 42;           // 1
float32 d = 1.0 / 3.0; // collapses to float precision
```

`int128`, `uint128` and `float128` are **not** really 128-bit. They are clamped
to `long long` and `double`. The "128" currently just means "the bigger one".
There is a special path for `uint64`/`uint128` variables and arrays that keeps
the original literal text alongside the number, because a `double` rounds large
unsigned values — that is why `uint64 m = 18446744073709551615;` prints
correctly even though it is past 2^53. The mirror is kept only when the literal
fits the type and is a plain run of decimal digits; put the value into
arithmetic and it rounds like any other double.

## Variables

```
int count = 10;
char c = 'A';
char *p = "text";
char buf[7] = "World";
gcChar s = "a longer string";
```

`const` is enforced **at run time**: assigning to it prints an error and
evaluates to 0.

`global` and `local` are the interesting ones:

```
int counter = 0;

int bump() {
    global counter;      // bind to the outer counter
    counter = counter + 1;
    return counter;
}

int scratch() {
    local base;          // owned by this call, freed on return
    base = 5;
    return base;
}
```

`global x;` inside a function means "bind to the `x` defined outside". If it does
not exist yet, it is created at 0 and kept after the call returns. Ordinary
locals are cleaned up on return. `inline`, `public` and `private` exist but are
no-ops — they are there so the language server recognises them, not as access
control.

## Operators

```
+  -  *  /  %
++  --
+=  -=  *=  /=
=  ==  !=  <  >  <=  >=
```

`=>` also lexes as `>=`.

Bit and boolean operators come in both symbolic and word form:

| Symbol | Word | Meaning |
| --- | --- | --- |
| `&&` | `AND` | logical and |
| `\|\|` | `OR` | logical or |
| `^` | `XOR` | bitwise xor |
| `~` | `NOT` | bitwise not |
| `!` | | logical not |
| `<<` | `LEFT_SHIFT` | shift left |
| `>>` | `RIGHT_SHIFT` | shift right |
| `&` | `BIT_AND` | bitwise and |
| `\|` | `BIT_OR` | bitwise or |

One caveat: `NOT x` flips bits (it resolves to `~`, not `!`). The unary `&` is
address-of, and its only real job is to flatten a struct's members when passing
it to a native module.

You can give operators names with `typedef`:

```
typedef && AND;
typedef ~  NOT;

int a = 10;
int b = 30;
int x = a XOR b;
```

After that the names behave like operators.

## Arrays and strings

```
int8 numbers[5] = {1, 2, 3, 4, 5};
char letters[5] = {'A', 'B', 'C', 'D', 'E'};
char greeting[14] = "Hello, World!";
char names[3][20] = { "Ali", "Veli", "Ayse" };
```

`char names[3][20]` is an array of strings — three slots of 20 characters.
`sizeof(numbers) / sizeof(numbers[0])` gives the element count, though **not for
the C reason**: `sizeof(array)` returns the element count and `sizeof(array[0])`
returns 1, so the end result matches C but the meaning is different.
`sizeof("text")` really is `strlen + 1`, and `sizeof(int)` returns a real byte
size. Indexing a string gives you the character code; assigning to an element
writes one char and does not truncate the string.

## struct, typedef, enum

```
struct Person {
    int id;
    int age;
    char name[20];
};

typedef struct {
    int id;
    int age;
    char name[20];
} User;
```

Structs can be built positionally (`{ 1, 25, "Ali" }`), by designation
(`{ .id = 2, .name = "Veli" }`), empty and filled later, copied from another
struct, or returned from a function. Arrays of structs and nested structs work.

When you hand a struct to a native function, its members unroll in declaration
order and are passed as arguments. That is the flattening rule from section 1,
and it is the only bridge between the two.

`enum` values start at 0 and increase; explicit values are not supported yet.

## Functions and control flow

```
void greet() { Stdio.printf("hello\n"); }
int add(int a, int b) { return a + b; }
```

Functions are collected before the body runs, so you can call one before it is
defined. `main` is called automatically at the end if present, and can take
`argc`/`argv`. Arguments are bound by value; string arguments are copied in.

```
if (a > b) { ... } else if (a == b) { ... } else { ... }
while (count < 10) { count++; }
for (int i = 0; i < n; i++) { ... }
switch (mode) { case 1: ... break; default: ... break; }
```

`break` and `continue` work. `switch` needs an explicit `break`, same as C.
There is a fail-safe against runaway loops: a `while` or `for` that runs more
than a million iterations aborts with "possible infinite loop". `for`
initializers are block-scoped.

## printf and scanf

Output uses `{}`, not `%`:

```
Stdio.printf("name: {} age: {} point: {.2f}\n", name, age, point);
```

`{}` prints the value; `{.Nf}` prints a float with N decimals; `\n`, `\t`, `\r`
are handled. Bare `printf(...)` and `scanf(...)` map to the Stdio module, so you
can drop the prefix.

`scanf` is a safe wrapper that writes into a variable:

```
int number = 0;
Stdio.scanf(number);       // reads a number
gcChar line = "";
Stdio.scanf(line);         // reads a line
```

It needs a real console, so a program that uses it under the IDE must carry
`#pragma commandline`.

## The standard modules

`Math` and `Stdio` are the two you use without a window.

```
#native <Math>
Math.randInt(0, 99);  Math.randFloat(0, 99);  Math.min(0, 99);  Math.max(0, 99);
Math.abs(-99);  Math.floor(9.99);  Math.ceil(9.01);  Math.round(9.5);
Math.sqrt(99);  Math.pow(2, 8);
Math.sin(90);  Math.cos(90);  Math.tan(90);       // degrees, not radians
Math.clamp(150, 0, 100);  Math.sign(-99);
Math.randBool();  Math.randChoice(1, 2, 3);
```

```
#native <Stdio>
Stdio.printf();  Stdio.scanf(variable);
Stdio.openFile(...);  Stdio.writeFile(...);  Stdio.appendFile(...);
Stdio.closeFile(...);  Stdio.fileExists(...);  Stdio.deleteFile(...);
Stdio.renameFile(...);  Stdio.fileSize(...);  Stdio.flushFile(...);
```

Both `openFile` and `openfile` are registered. `readFile(path_or_handle)`
reads up to 65,535 bytes and returns the number read, or -1 on failure. Read
the text through `Stdio.LastStringLen()` and `Stdio.LastStringByte(i)`. The
buffer is reused by subsequent reads and stops at the first NUL when accessed
as text. Opened handles can be passed to read, write, append and close.
`Stdio.scanf` is handled by the GCL runner, which reads into the supplied
variable.

## Physics and voxels

The native modules include the following additional facilities.

- `#native <Box3D>` exposes `Init`, `Reset`, `AddBox`, `Step`,
  `DrawBoxes`, `BodyCount`, `ContactCount`, `TreeHeight` and `WorkerCount`.
  AddBox accepts a position and optional velocity. Step accepts a time step
  greater than zero and at most 0.1 seconds. The wrapper tracks up to 512 boxes.
  See [the physics benchmark](examples/raylib_3d_physics_benchmark/).
- `#native <Voxel>` provides the chunk generation, meshing, block access,
  lighting and save operations used by the Minecraft Indev example below.

## C tooling

On Linux, `gcl -test file` analyzes C sources using the C toolchain.
A directory can also be passed to scan C files. For a GCL-only file, the
command runs the GCL script. Hybrid files use `#c_include true` to include
a C section. The GCL section is also run when present.

`gcl -crun file` analyzes and runs C, and `gcl -cbuild file [-o path]`
analyzes and builds an executable. Both also run any GCL section.
The default C output path is `build/<source-name>`. These C commands are
unsupported on Windows. See [the legacy examples](examples/gcl_legacy/).

## Minecraft Indev example

The `examples/minecraft_indev_gcl/` example uses GCL and Raylib with the
native `Voxel` module. It includes chunk streaming, terrain and caves, ore
veins, lighting, collision, block interaction, a hotbar and world saves.

From the repository root, after building GCL, run

```sh
_temp/language-build/gnuLinux/gcl -run examples/minecraft_indev_gcl/main.gcsf
```

See the [example README](examples/minecraft_indev_gcl/README.md) for controls,
save limits and the features still missing from the upstream Indev game.

## Projects

`gcl -new <path>` scaffolds this layout:

```
ProjectName/
    assets/       icon.png (the default gnuchan logo, also the built exe's icon)
    external/     .so/.dll dropped here for #extern
    include/      .gcsf files for #include
    lib/          .gclib files
    out/          the executable and its .gcBundle after -build
    main.gcsf
    project.gcdata
    export_presets.cfg
```

`project.gcdata` is JSON. The CLI build reads `project_name` for the
output name and uses `icon` when applying the executable icon. The scaffold
also records runtime options and paths. Their presence does not make every
field a build setting.

```
gcl -build project.gcdata [-o dir]
```

The existing -build command packages the current GCL runtime. For another
platform, use -export with a named preset from export_presets.cfg. Each preset
selects a prebuilt export template containing that target's GCL executable and
Library modules.

In the IDE, open **Project → Build Project** to select a separate ZIP and
export action for Linux, Windows and Browser. The GitHub release includes
`gcl-template-browser-wasm32-<version>.zip` alongside the Linux and Windows
templates. Choose the matching ZIP in that platform's row; the IDE extracts it
to a temporary GCL export folder before exporting the project.

    gcl -export project --list-presets
    gcl -export project --preset linux-x86_64 --templates templates

The exported directory contains the target executable and project_name.gcBundle.
Keep output under .gcl_exports/ so export artifacts stay out of later bundles.
Create a template with the matching CMake toolchain, then install it under
templates/<template-name>. Browser exports produce an HTML page and require
HTTP(S) hosting. See src/build/BUILD_API.md for the preset fields, template
layout and C API.

## Environment variables

| Variable | Purpose |
| --- | --- |
| `GCL_PROJECT_DIR` | project root used for assets and source resolution |
| `GCL_SHARED_FILE` | path to the shared value store |
| `GCL_TERMINAL` | set to `1` under `#pragma commandline`; children open their own terminals |
| `GCL_TERMINAL_CMD` | (Linux) override the terminal emulator used for spawning |
| `GCL_EXE_PATH` | path to `gcl`; the IDE uses it to invoke `-run`/`-new`/`-build` |
| `GCL_EXPORT_TEMPLATES_DIR` | parent directory containing platform export templates |
| `GCL_MAX_CALL_DEPTH` | override the runner call-depth limit |
| `GCL_MAX_LOOP_ITERATIONS` | override the loop iteration limit |

## Building GCL itself

GCL uses CMake and a C compiler. From the repository root:

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The default configuration downloads pinned Raylib, Raygui and Box3D sources
into `_temp/<platform>/` when missing. Linux graphics builds need X11 and
OpenGL development libraries. Set `GCL_DEPS` to an existing dependency directory
or disable fetching with `-DGCL_FETCH_DEPS=OFF`. A headless build can use
`-DGCL_GRAPHICS=OFF`. Set `-DGCL_BOX3D=OFF` to omit Box3D.

The output is in `build/bin/`, with native modules in `Library/` and the
editor in `Programs/`. Use `cmake --install build --prefix <directory>` to
stage the runtime layout. GCL itself requires no Lua or Python runtime.

## Continuous integration

The GitHub Actions workflow builds and tests Linux and Windows artifacts.

## Releasing

The version lives in **`version.txt`** at the repository root, and that file is
the only place it is written by hand. To publish:

1. Edit `version.txt` — one line, e.g. `0.2.0`.
2. Commit and push.

That is the whole procedure. On the push, both platforms build; when they both
pass, a `release` job reads `version.txt` and publishes
[github.com/gnuchanos/gcl/releases](https://github.com/gnuchanos/gcl/releases)
with the tag `v<version>` (so `version.txt` containing `0.2.0` publishes
`v0.2.0`), release notes generated from the commits, and two archives — the
full Linux tree as `gcl-linux-<version>.zip` and the Windows tree as
`gcl-windows-<version>.zip`.

The release job checks whether `v<version>` already exists. If it exists,
the job leaves that release unchanged. If it does not exist, a successful
workflow can publish it even when `version.txt` was unchanged in that push.

A few consequences of that rule, so they are not surprises:

- **The release runs only if both builds pass.** If Windows is red, nothing is
  published — a release with one platform in it would look like it covered both.
- **The version is not compared for ordering.** `0.10.0` and `0.9.0` are just
  different strings; going "back" to an older number is allowed if you type it.
- **There is no version string in the code yet.** `version.txt` is read by the
  release job alone. Baking it into the binary (a `--version` flag) is a
  separate change.

## Known limitations

A short honest list:

- **No real 128-bit types.** `int128`/`uint128`/`float128` clamp to 64-bit/`double`.
- **Numbers use `double` in the runner.** Large integers lose precision once
  they enter arithmetic, even though the literals print correctly.
- **`#warning`/`#debug` never abort.** Only `#error` stops the build.
- **`#extern`/`#register` support only a few calling shapes.**
- **`Stdio.readFile` uses a text buffer limited to 65,535 bytes per read.**
- **`enum` has no explicit values.**
- **`sizeof(array)` returns an element count, not bytes.**
- **`const` is checked at run time**, not compile time.
- **Undefined variables are a runtime error**, printed to stderr; the expression
  can be handled by the runtime error machinery.


## License

GPL3.
