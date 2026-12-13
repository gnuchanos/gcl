/*

#native <RaylibRender>

Raylib.InitWindow(1280, 720, "GCL Project");

RaylibRender.FullScreenRenderResolution(320, 180);

while (!Raylib.WindowShouldClose()) {
    Raylib.BeginDrawing();
    Raylib.ClearBackground(Raylib.BLUE);
    ...                        # 320x180'de cizilir
    Raylib.EndDrawing();       # ekrana gerilir
}

Bu modul, cizimi DUSUK COZUNURLUKTE yapip sonucu ekranin TAMAMINA gerer -
bir PS2 emulatorunun "internal resolution" ayari gibi. Amac performans:
fragment maliyeti cozunurlugun KARESIYLE artar, yani 1920x1080'de cizilen
bir kare 320x180'de ~36 kat daha az is yapar. Zayif bir dizustu icin
"kabul edilebilir" ile "oynanamaz" arasindaki fark budur.

NEDEN CALISIR: isin pahali kismi (arazi, golgelendirme, isik, su) dusuk
cozunurlukte kosar; ekrana gerdirme ise TEK bir doku cizimidir - dortgen
basina bir fragment, yani ihmal edilebilir. Emulatorlerin yaptigi tam
olarak budur.

---- BURADA YAPILAN, RAYLIB'IN KENDI YOLUYLA YAPILAMAZ ----

raylib'in `BeginTextureMode`/`EndTextureMode` cifti vardir ve script bunlari
kendisi kullanabilir. Ama o zaman script'in HER cizim blogunu elle sarmasi
gerekir; modulun varlik sebebi bunu TEK SATIRA indirmektir. Bu yuzden:

  Raylib.BeginDrawing()  ->  modul ACIKSA  BeginTextureMode(rt)
  Raylib.EndDrawing()    ->  modul ACIKSA  EndTextureMode + ekrana ger + bitir

Bunun icin `gcl_raylib.c` iki yerde bu modulu ARAR (bkz. gcl_raylib.c:
`render_hook_begin` / `render_hook_end`). Modul yuklu DEGILSE sembol
bulunamaz ve her sey raylib'in normal yoluyla isler - yani bu modulu
kullanmayan hicbir program etkilenmez.

---- TUM RAYLIB CAGRILARI DLL'DEN COZULUR ----

Bu, dosyanin en onemli kurali. Moduller raylib TIPLERI icin kendi
kopyalarini tasir ama GL DURUMU (matris yigini, bagli framebuffer, viewport)
surec genelindedir ve TEK olmalidir. Statik `libraylib.a` uzerinden cagrilan
bir `BeginTextureMode`, Raylib.dll'in actigi pencereden HABERSIZ ayri bir
rlgl durumuna yazar; sonuc "hicbir sey degismedi" ya da "ekran karardi"
olur. `gcl_SimpleLight.c` bunu bir kez tam olarak yasamistir; ayni tuzaga
dusmemek icin buradaki her fonksiyon `gcl_module_symbol("Raylib.dll", ...)`
ile cozulur.

---- PENCERE BOYUTU VE IC RENDER COZUNURLUGU ----

`InitWindow(width, height, ...)` oyun penceresinin cikis boyutunu belirler.
`FullScreenRenderResolution(width, height)` bu pencereyi DEGISTIRMEZ; yalnizca
ic render texture boyutunu belirler. Her kare, ic texture mevcut oyun
penceresinin render alanina kompozitlenir. Ornegin 1024x768 pencere ve
320x240 render hedefi, ayni 4:3 goruntuyu dusuk maliyetle cizer; hedefin
pencereyi asmasi veya pencereyi monitore tasimasi mumkun degildir.

---- FARE ----

Dusuk cozunurlukte cizerken pencere hala 1920 piksel genistir: `GetMouseX()`
0..1919 dondurur ama oyun 0..319 bekler. Fare olcegi RT'ye eslenir.

---- GETSCREENWIDTH NE DER ----

Modul acikken `Raylib.GetScreenWidth()`/`GetScreenHeight()` ve
`GetRenderWidth()`/`GetRenderHeight()` RT boyutunu dondurur (bkz.
gcl_raylib.c). Dogru olan budur: cizim yuzeyi artik RT boyutudur, ve
yerlesimini ekrana gore hesaplayan bir arayuz aksi halde yanlis yerlere
cizer.

---- EN-BOY ORANI: TAM EKRAN GERDIRME ----

`composite()` RT'yi ekranin tamamina gerer; siyah bant birakmaz. Bu nedenle
ic cozunurluk ekrani oranina uymalidir: 16:9 ekran icin 320x180 kullanin.
320x240 (4:3) gibi farkli oranlar tam ekran doldurulurken yatay/dikey
gerilme yapar ve gorus alanini bozar. Fare olcegi de goruntuyle ayni sekilde
eslenir.

---- BILINEN SINIR ----

`Raylib.GetMonitorWidth/Height` pencerenin gercek boyutunu vermeye devam
eder; olceklendirilmemistir.

`composite()` oyun penceresinin render boyutunu HER karede yeniden okur, ama
RT boyutu `FullScreenRenderResolution` cagrildigi anda sabitlenir. Pencere
sonradan elle boyutlandirilirsa goruntu yeni pencereyi dolduracak sekilde
gerilir.
*/

#include "gcl_module.h"
#include "raylib.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- sabitler ---------- */

#define RAYLIB_DLL "Raylib.dll"

#define DEFAULT_WIDTH  320
#define DEFAULT_HEIGHT 240

/* Bir doku boyutu icin alt ve ust sinir. Alt sinir: 16x16'nin altinda
   cizilecek bir sahne yoktur, ve 0 bir bolme hatasina goturur (fare
   olcegi g_w/screen_w). Ust sinir: ekrandan buyuk bir RT "dusuk
   cozunurluk" degildir, yanlislikla yazilmis bir sayidir. */
#define MIN_SIDE 16
#define MAX_SIDE 8192

/* ---------- raylib API'si, DLL'den cozulmus ---------- */

/* Hicbiri statik link EDILMEZ. Gerekcesi dosya basindaki "TUM RAYLIB
   CAGRILARI DLL'DEN COZULUR" notunda. */
typedef struct RenderApi {
    bool (*is_window_ready)(void);
    int  (*get_screen_width)(void);
    int  (*get_screen_height)(void);

    RenderTexture2D (*load_render_texture)(int, int);
    void (*unload_render_texture)(RenderTexture2D);
    bool (*is_render_texture_valid)(RenderTexture2D);
    void (*begin_texture_mode)(RenderTexture2D);
    void (*end_texture_mode)(void);

    void (*begin_drawing)(void);
    void (*end_drawing)(void);
    void (*draw_texture_pro)(Texture2D, Rectangle, Rectangle, Vector2,
                             float, Color);
    void (*set_texture_filter)(Texture2D, int);
    void (*set_mouse_scale)(float, float);
} RenderApi;

static RenderApi g_api;
static int g_api_loaded = 0;

/* Bir sembolu cozerken `tried` bayragi tutulur: dlsym/GetProcAddress her
   karede cagrilacak kadar ucuz degildir ve sonuc zaten degismez. */
#define LOAD(field, name) \
    g_api.field = (void *)gcl_module_symbol(RAYLIB_DLL, name)

static void load_api(void) {
    if (g_api_loaded) return;
    g_api_loaded = 1;

    memset(&g_api, 0, sizeof(g_api));

    LOAD(is_window_ready,        "IsWindowReady");
    LOAD(get_screen_width,       "GetScreenWidth");
    LOAD(get_screen_height,      "GetScreenHeight");

    LOAD(load_render_texture,    "LoadRenderTexture");
    LOAD(unload_render_texture,  "UnloadRenderTexture");
    LOAD(is_render_texture_valid,"IsRenderTextureValid");
    LOAD(begin_texture_mode,     "BeginTextureMode");
    LOAD(end_texture_mode,       "EndTextureMode");

    LOAD(begin_drawing,          "BeginDrawing");
    LOAD(end_drawing,            "EndDrawing");
    LOAD(draw_texture_pro,       "DrawTexturePro");
    LOAD(set_texture_filter,     "SetTextureFilter");
    LOAD(set_mouse_scale,        "SetMouseScale");
}

/* ---------- durum ---------- */

static int g_enabled = 0;      /* cizim RT'ye yonlendiriliyor mu */
static int g_in_frame = 0;     /* Begin gordük, End bekleniyor */
static int g_width = 0;        /* ic cozunurluk */
static int g_height = 0;
static RenderTexture2D g_target;
static int g_target_valid = 0;

/* Farenin en son hangi ekran boyutuna gore olceklendigi. Pencere
   boyutu degistiginde olcek yeniden uygulanir. */
static int g_mouse_scaled_w = 0;
static int g_mouse_scaled_h = 0;
static float g_mouse_scale_x = 1.0f;
static float g_mouse_scale_y = 1.0f;

static double num_arg(int argc, const char **argv, int i) {
    if (i >= argc || !argv || !argv[i]) return 0.0;
    return atof(argv[i]);
}

static int clamp_side(double v, int fallback) {
    int side = (v > 0.0) ? (int)(v + 0.5) : fallback;
    if (side < MIN_SIDE) side = MIN_SIDE;
    if (side > MAX_SIDE) side = MAX_SIDE;
    return side;
}

/* ---------- cevreleme ---------- */

static void release_target(void) {
    if (g_target_valid && g_api.unload_render_texture) {
        g_api.unload_render_texture(g_target);
    }
    g_target_valid = 0;
    memset(&g_target, 0, sizeof(g_target));
}

static void release_all(void) {
    release_target();
    g_enabled = 0;
    g_in_frame = 0;
    g_width = 0;
    g_height = 0;
    g_mouse_scaled_w = 0;
    g_mouse_scaled_h = 0;
    g_mouse_scale_x = 1.0f;
    g_mouse_scale_y = 1.0f;
    if (g_api.set_mouse_scale) g_api.set_mouse_scale(1.0f, 1.0f);
}

/* Farenin olcegini RT boyutuna esle - gerekcesi dosya basindaki "FARE"
   notunda. Pencere boyutu degistiginde yeniden uygulanir. */
static void apply_mouse_scale(void) {
    int sw = g_api.get_screen_width ? g_api.get_screen_width() : 0;
    int sh = g_api.get_screen_height ? g_api.get_screen_height() : 0;
    if (sw <= 0 || sh <= 0 || !g_api.set_mouse_scale) return;
    if (sw == g_mouse_scaled_w && sh == g_mouse_scaled_h) return;

    g_mouse_scale_x = (float)g_width / (float)sw;
    g_mouse_scale_y = (float)g_height / (float)sh;
    g_api.set_mouse_scale(g_mouse_scale_x, g_mouse_scale_y);
    g_mouse_scaled_w = sw;
    g_mouse_scaled_h = sh;
}

GCL_EXPORT void gcl_render_unscale_mouse_delta(double *dx, double *dy) {
    if (dx && g_mouse_scale_x > 0.0f) *dx /= (double)g_mouse_scale_x;
    if (dy && g_mouse_scale_y > 0.0f) *dy /= (double)g_mouse_scale_y;
}

/* RT icerigini ekranin TAMAMINA ger.

   KAYNAK DORTGENIN YUKSEKLIGI NEGATIFTIR ve bu bir yazim hatasi degildir:
   raylib'de render texture'lar ALT-SOL kokenlidir, yani oldugu gibi
   cizilirse goruntu TERS gelir. Negatif yukseklik dikey ekseni cevirir -
   raylib'in kendi orneklerinde de kullanilan yol budur. */
static void composite(void) {
    int sw = g_api.get_screen_width ? g_api.get_screen_width() : 0;
    int sh = g_api.get_screen_height ? g_api.get_screen_height() : 0;
    if (sw <= 0 || sh <= 0 || !g_api.draw_texture_pro) return;

    Rectangle source = { 0.0f, 0.0f,
                         (float)g_target.texture.width,
                        -(float)g_target.texture.height };
    Rectangle dest   = { 0.0f, 0.0f, (float)sw, (float)sh };
    Vector2   origin = { 0.0f, 0.0f };

    g_api.draw_texture_pro(g_target.texture, source, dest, origin, 0.0f,
                           WHITE);
}

/* ---------- gcl_raylib.c'nin CAGRIDIGI KAPILAR ----------

   Bu uc sembol modulun KENDI icin degil, Raylib modulu icin vardir:
   `Raylib.BeginDrawing()` ve `Raylib.EndDrawing()` cerceveyi buraya
   devreder (bkz. gcl_raylib.c: render_hook_begin/render_hook_end). */

/* 1 dondururse cagiran `BeginDrawing()` CAGRMAZ - cerceve RT icinde
   baslamistir.

   SIRA `BeginDrawing` SONRA `BeginTextureMode`DIR ve bu, raylib'in kendi
   render-texture ornegiyle (core_render_texture.c) aynidir. Ikisi yer
   degistirirse cerceve calismaz:

     * `BeginDrawing` `CORE.Window.rendering` bayragini kurar, pencere
       viewport'unu ve ekran olcegini hazirlar. `BeginTextureMode` BU
       BAYRAGI KURMAZ.
     * Bu yuzden yalnizca `BeginTextureMode` cagrilirsa `EndDrawing` "once
       BeginDrawing cagir" diye uyarip HICBIR SEY cizmez ve ekran hic
       guncellenmez - pencere bos ya da donuk kalir.

   Once pencere cercevesi acilir, sonra cizim yuzeyi RT'ye cevrilir; RT
   kapaninca cerceve HALA aciktir ve geri germe ayni cercevenin icine
   yapilir. */
GCL_EXPORT int gcl_render_begin(void) {
    load_api();
    if (!g_enabled || !g_target_valid || !g_api.begin_texture_mode) return 0;
    if (g_in_frame) return 1;      /* zaten RT icinde: ikinci Begin zararsiz */
    if (!g_api.begin_drawing) return 0;

    g_api.begin_drawing();
    g_api.begin_texture_mode(g_target);
    g_in_frame = 1;
    return 1;
}

/* 1 dondururse cagiran `EndDrawing()` CAGRMAZ - cerceve burada bitmistir.
   0 dondururse modul devrede degildir ve raylib'in normal yolu isler. */
GCL_EXPORT int gcl_render_end(void) {
    load_api();
    if (!g_enabled || !g_target_valid || !g_in_frame) return 0;
    if (!g_api.end_texture_mode || !g_api.begin_drawing || !g_api.end_drawing) {
        g_in_frame = 0;
        return 0;
    }

    /* Cizim yuzeyini pencereye geri cevir. Cerceve KAPANMAZ: `BeginDrawing`
       bir kez, yukarida cagrildi. */
    g_api.end_texture_mode();
    g_in_frame = 0;

    /* Ayni cercevenin ikinci yarisi: RT'yi ekrana ger ve cerceveyi kapat.
       `composite` cagrilmadan once fare olcegi tazelenir, cunku bu kare
       icin okunacak fare konumu RT uzayinda olmalidir. */
    apply_mouse_scale();
    composite();
    g_api.end_drawing();
    return 1;
}

/* RT boyutu, modul acikken; degilse `fallback` aynen geri verilir. */
GCL_EXPORT int gcl_render_screen_width(int fallback) {
    return g_enabled ? g_width : fallback;
}

GCL_EXPORT int gcl_render_screen_height(int fallback) {
    return g_enabled ? g_height : fallback;
}

/* Pencere kapanmadan once cagrilir (bkz. gcl_raylib.c: fn_CloseWindow).
   RT'nin GL kaynaklari pencere yokken serbest birakilamaz. */
GCL_EXPORT void gcl_render_shutdown(void) {
    load_api();
    release_all();
}

/* ---------- uyeler ---------- */

/* FullScreenRenderResolution(width, height)

   Oyun penceresini degistirmeden HER kareyi `width` x `height` ic render
   hedefinde cizer ve hedefi pencerenin render alanina gerer. Cozunurluk
   verilmezse 320x240 kullanilir. */
static double fn_fullscreen_resolution(int argc, const char **argv) {
    int want_w, want_h;
    load_api();

    if (!g_api.is_window_ready || !g_api.is_window_ready()) {
        fprintf(stderr,
                "RaylibRender.FullScreenRenderResolution: window not ready "
                "(call Raylib.InitWindow first) - call skipped\n");
        return 0.0;
    }
    if (!g_api.load_render_texture) {
        fprintf(stderr,
                "RaylibRender.FullScreenRenderResolution: Raylib module is not "
                "loaded - call skipped\n");
        return 0.0;
    }

    want_w = clamp_side(num_arg(argc, argv, 0), DEFAULT_WIDTH);
    want_h = clamp_side(num_arg(argc, argv, 1), DEFAULT_HEIGHT);

    /* Onceki hedefi birak: RT boyutu degisirse yeni bir doku ayirmak gerekir. */
    release_target();

    g_target = g_api.load_render_texture(want_w, want_h);

    if (g_api.is_render_texture_valid && !g_api.is_render_texture_valid(g_target)) {
        fprintf(stderr,
                "RaylibRender.FullScreenRenderResolution: could not make a "
                "%dx%d render target - call skipped\n", want_w, want_h);
        release_target();
        return 0.0;
    }

    /* NOKTA SUZME. Emulator gorunumu budur: RT ekrandan BUYUK oldugu icin
       dogrusal suzme her pikseli bulandirir; nokta suzme kare pikseli net
       tutar. GL_LINEAR isteyen bir script SetTextureFilter ile
       degistirebilir - doku tutamaci Raylib.LastSlot/Handle ile degil,
       dogrudan `RaylibRender` altinda verilir. */
    if (g_api.set_texture_filter) {
        g_api.set_texture_filter(g_target.texture, TEXTURE_FILTER_POINT);
    }

    g_target_valid = 1;
    g_width = want_w;
    g_height = want_h;
    g_enabled = 1;
    g_in_frame = 0;

    /* Pencere ile ic hedef arasindaki fare olcegini hemen tazele. */
    g_mouse_scaled_w = 0;
    g_mouse_scaled_h = 0;
    apply_mouse_scale();

    return 0.0;
}

/* Disable() - normal cizime don. Pencere boyutu degistirilmez. */
static double fn_disable(int argc, const char **argv) {
    (void)argc; (void)argv;
    load_api();

    if (g_enabled) {
        release_all();
    }
    return 0.0;
}

static double fn_enabled(int argc, const char **argv) {
    (void)argc; (void)argv;
    return g_enabled ? 1.0 : 0.0;
}

static double fn_internal_width(int argc, const char **argv) {
    (void)argc; (void)argv;
    return (double)g_width;
}

static double fn_internal_height(int argc, const char **argv) {
    (void)argc; (void)argv;
    return (double)g_height;
}

#define E(NAME, STR) { STR, fn_##NAME }

static const GclNativeEntry g_entries[] = {
    E(fullscreen_resolution, "FullScreenRenderResolution"),
    E(disable,               "Disable"),
    E(enabled,               "Enabled"),
    E(internal_width,        "InternalWidth"),
    E(internal_height,       "InternalHeight"),
};

GCL_EXPORT const GclNativeEntry *gcl_raylibrender_get_functions(int *count) {
    *count = (int)(sizeof(g_entries) / sizeof(g_entries[0]));
    return g_entries;
}
