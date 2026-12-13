# GCL Game Engine Roadmap (IDE + Engine)

## Hedef

Bu ürün yalnızca bir level editor değil, GCL'nin Godot benzeri oyun motorudur.
İş bölümü Unity + VS Code yaklaşımına yakındır: oyun kodu GCL IDE'de yazılır;
görsel sahne, entity, asset ve viewport işleri GCL Engine'de yapılır. İkisi
aynı proje ve `project.gcdata` kaynağını kullanır. Engine hem görsel çalışma
alanı hem de oyunun çalıştırıldığı runtime/host olacaktır; mevcut `gcl-engine`
henüz bu hedefin ilk editör dilimidir. GCL oyun davranışını ve gerektiğinde
sahne üretimini yönetir. Lua ve Python, GCL'nin henüz sağlamadığı işleri
yardımcı worker'larda yapıp sonucu GCL'ye aktarır; ana oyun döngüsünü veya
render thread'ini bloklamaz.

Öncelik sırası: önce doğru veri modeli ve dikey çalışan basit sahne, ardından
ölçülmüş performans iyileştirmeleri. Bu belge takvim değil; bağımlılıkları ve
tamamlanma koşullarını tanımlar.

## Mimari sınırlar

- **Proje ve sahne ayarları ayrı kapsam taşır:** oyun penceresi/render
  çözünürlüğü, arayüz tercihleri ve Engine'in 60 FPS sınırı yalnızca
  `project.gcdata` içindeki `game_settings` alanında tutulur. Her sahnenin
  ışıklandırma/ton eşleme ayarları kendi `scene_settings` alanında saklanır:
  ana sahne için `project.gcdata`, diğer sahneler için kendi
  `scenes/*.gclscene` dosyası. Bir sahneye geçmek oyun çözünürlüğünü değiştirmez.
- **Sahnenin kalıcı kaynağı:** `project.gcdata` ana sahneyi ve proje genel
  ayarlarını; `scenes/*.gclscene` ise diğer sahnelerin entity/component ve
  sahneye özel ayarlarını taşır. GCL kaynak dosyaları oyun kodu olarak kalır.
- **Kod ve görsel üretim birlikte çalışır:** GCL IDE kod yazma, debug ve build
  tarafıdır; GCL Engine sahne/asset düzenleme ve playtest/runtime tarafıdır.
  Engine, IDE'nin yerine geçen ikinci bir kod editörü olmayacaktır.
- **Kalıcı ID ve runtime handle farklıdır:** JSON'da sahneler arasında
  değişmeyen entity ID kullanılır. ECS içindeki index/generation handle'ı
  yalnızca o çalışan world için geçerlidir.
- **Asset dosyaları ayrı kalır:** model ve texture byte'ları `assets/` altında;
  JSON yalnızca göreli asset yolu ve import/renderer ayarlarını tutar. GPU
  handle'ları ve cache verisi kaydedilmez.
- **IDE ve engine ayrı süreçlerdir:** IDE dosyaları ve kullanıcı arayüzünü
  yönetir. Uzun yaşayan engine süreci render, runtime ve GPU kaynaklarının
  sahibidir. İletişim sürümlü yerel IPC ve toplu değişiklikler üzerinden olur;
  her frame'de tüm sahne JSON'u gönderilmez.
- **Worker thread'leri sınırlı sorumludur:** her Lua/Python interpreter state'i
  yalnızca sahibi olan worker thread'de kullanılır. Worker GCL/ECS belleğine
  veya GPU kaynaklarına doğrudan dokunmaz; mesajı GCL ana thread'ine gönderir.
  GCL mesajları frame/tick sınırında uygular.
- Mevcut `Embed.Run` Lua/Python'ı child process olarak başlatıyor; bu davranış,
  özellikle ayrı Raylib pencereleri isteyen mevcut projeler için korunur.
  Yardımcı işler için ayrı worker-thread API'si eklenir. Mevcut
  `gcl_shared_state` key/value köprüsü yüksek frekanslı scene/engine protokolü
  olarak kullanılmaz.

## Aşamalar

### İlerleme özeti — 2026-12-06

| Aşama | Durum | Biten / kalan |
|---|---|---|
| 0. Sözleşmeler ve ölçüm | Kısmi | ECS v1 ve kalıcı ID yaklaşımı tanımlı; referans performans ölçümü eksik. |
| 1. ECS ve `project.gcdata` | Kısmi | Load/save, Transform, entity create/delete, `static_model.asset` mutation ve kaydedilen Terrain source seçimi (`generate`/`obj`) var; Generate modu prosedürel terrain mesh'i üretir (size/height/seed, cache'lenir), Inspector’dan OBJ'ye bake edilebilir (`assets/generated/`), ancak gelişmiş terrain generation, engine world bağlantısı ve command buffer eksik. |
| 2. Engine ve statik modeller | Kısmi | `gcl-engine`, `gcl -engine`, scene'e göre ilk kamera kadrajı ve Blender tarzı kamera navigasyonu var; oyun ayarları proje geneline, exposure/tonemapping ve ambient/directional/point lighting sahneye özel olacak şekilde ayrıldı. GLSL tabanlı realtime aydınlatma ve yerleşik primitive'ler için kaydedilen material override'ları eklendi. OBJ kaynaklı terrain component'i mevcut model cache ve renderer ile çizilir; terrain material'ları mevcut PBR/HDR texture akışını kullanır. Inspector'dan Radiance `.hdr` float texture ve yaygın LDR formatları atanabiliyor; gerçek float HDR render target, bloom, shadow-map render'ı ve görsel smoke testi hâlâ eksik. |
| 3. IDE–engine dikey dilim | Kısmi | Resizable GNU FreeMono UI (28 px varsayılan, Purple tema), Scene Tree seçme/silme/primitive ekleme, viewport'tan mesh tıklayarak seçim, `scenes/*.gclscene` sekmeleri ve sahne ekleme, FPS Player kamera seçimi (Default Camera, FPS Camera, Action Camera 3D), component'e göre Inspector, Terrain source seçimi (Generate/OBJ), Generate terrain parametreleri (Size/Height/Seed) ve Bake-to-OBJ, Shift+S snap menüsü, 2D canvas preview ve kalıcı ayarlar eklendi; gelişmiş terrain generation, hiyerarşik node modeli, 2D UI node yerleştirme, dock resizing, signal runtime, gizmo ve IDE IPC eksik. |
| 4. FPS başlangıcı/loading screen/worker'lar | Kısmi | Her yeni projeye tek FPS Player ekleniyor; eski sahne engine'de açılınca eksik oyuncu otomatik tamamlanıyor. F5 playtest'te gravity, jump ve capsule tabanlı mesh çarpışması var. Loading screen için `game_settings` veri modeli (title/background/tip) eklendi; kişiselleştirilebilir loading screen UI/runtime ve Lua/Python worker-thread API'si yok. |
| 5. Culling/chunk/perf | Başlanmadı | Frustum/occlusion culling, chunk ve ölçülmüş optimizasyon yok. |
| 6. Tam fizik collision/karakter düzenleme | Kısmi | Engine playtest'te capsule tabanlı çok adımlı mesh çarpışması (triangle resolve) var; tam swept/step/pushout sertleştirmesi ve collider ayarları eksik. |

### 0. Sözleşmeler ve ölçüm temeli — Kısmi

- `project.gcdata` ECS şemasının sürümünü, kalıcı entity ID biçimini, asset
  yollarını ve hata raporlama biçimini netleştir.
- Runtime entity handle'larının sahne dosyasına yazılmadığını garanti et.
- Referans bir küçük sahne ve tekrarlanabilir performans ölçümü oluştur:
  frame time, draw call, yükleme süresi, CPU/GPU bellek ve entity/model sayısı.
  Sayısal hedefleri bu baseline görüldükten sonra belirle.
- Başarı koşulu: bilinmeyen/bozuk sahne verisi açık hata verir; mevcut proje
  alanları kaybolmadan round-trip yapılabilir.

### 1. ECS ve `project.gcdata` yükleme/kaydetme — Kısmi

- Mevcut generational entity ve packed Transform temelini gerçek engine
  world'üne bağla. Sonraki component havuzları dense/sparse erişimi sürdürür.
- İlk kalıcı component'ler: `transform` ve `static_model` asset referansı.
  Transform pozisyon, derece cinsinden rotasyon ve scale taşır; material
  override'ları renderer aşamasında eklenir.
- Terrain entity normal sahne nesnesi gibi eklenir; Inspector'da kaynak
  `Generate` veya `OBJ` olarak seçilir. OBJ kaynağı Project Explorer'da
  seçilip Inspector'dan atanır ve mevcut model renderer/cache hattında çizilir.
  Terrain PBR material'ları statik modellerle aynı HDR texture akışını kullanır.
  `Generate` modu artık prosedürel bir heightmap mesh üretir ve model
  cache üzerinden render/collision hattına girer. Inspector'da Size/Height/Seed
  parametreleri ayarlanabilir; **Bake to OBJ** aksiyonu bu mesh'i
  `assets/generated/<id>.obj` olarak yazar ve terrain kaynağını OBJ'ye çevirir
  (one-shot bake). Daha gelişmiş noise katmanları/erosion sonraki özelliktir.
- Şema sürümü ve migration ekle; kaydetmeyi atomik yap, hatalı asset yolunu
  sessizce yok saymak yerine entity/alan bilgisiyle raporla.
- Scene düzenleme ve GCL runtime world değişikliklerini command buffer/dirty
  değişiklikleriyle uygula; aynı entity'ye frame başına tam JSON parse etme.
- Test kapısı: load-save-load aynı entity ve component içeriğini üretmeli;
  silinmiş/reused runtime handle eski JSON ID'siyle karışmamalı.

### 2. Engine host ve statik model rendering — Kısmi

- Engine host'u IDE'den bağımsız başlatılabilen, sürekli çalışan bir süreç yap.
  İlk sürüm tek scene ve tek render penceresine odaklanır.
- Önce statik OBJ yükle; ardından glTF 2.0 (`.gltf`/`.glb`) için desteklenen
  özellikleri açıkça belirle. İlk kapsam geometri, normal, UV, temel material
  ve texture'dır; skeletal animation bu aşamanın dışında kalır.
- Model/texture resource cache, tekrar kullanılan GPU kaynakları ve doğru
  unload/ref-count ömrü ekle. Dosya okuma/decode arka planda olabilir; GPU
  upload ve Raylib/GL çağrıları engine render thread'inde kalır.
- UV kullanan texture material'larını ve basit emissive/glow material'ını
  destekle. İlk glow emissive renk/texture olarak başlar; bloom/post-process
  ayrı ve ölçümle gerekçelendirilecek bir geliştirmedir.
- İlk realtime lighting diliminde exposure, Reinhard/ACES ton eşleme, ambient,
  directional light ve sahne başına en fazla 32 point light scene ayarlarında
  saklanır. Engine Settings ışıkları tür ikonlu listeden seçtirir ve yalnızca
  seçili ışığın özelliklerini gösterir. 3D viewport her point light için
  konum işaretçisi ve etki yarıçapı küresi/çemberi çizer; gizmo'lar depth test
  dışında çizilerek kesişen etki alanlarında z-fighting önlenir. Mevcut OBJ
  mesh texture'ı özel GLSL aydınlatma shader'ında örneklenir.
  Oyun penceresi ve render çözünürlüğü `project.gcdata` içindeki tekil
  `game_settings` kaynağından okunur; sahne dosyaları bunları taşımaz. Her
  sahne yalnızca kendi `scene_settings` ışıklandırma değerlerini taşır.
  Yerleşik Cube, Sphere, Cylinder, Plane ve Cone için Inspector'da entity başına
  base color, metallic, roughness, emission color/strength ve albedo texture
  override'ı bulunur. Radiance `.hdr` dosyaları Raylib'de float RGB olarak
  yüklenir; `.png`, `.jpg`, `.bmp`, `.tga`, `.qoi` ve `.dds` de atanabilir.
  Texture yolu `mesh_material.texture_asset` alanında kaydedilir ve shader
  texture değerlerini scene tone mapping'ine taşır. Model, ses, texture ve
  skybox referansları yalnızca proje içindeki `assets/` altından seçilir;
  harici dosyalar Project Explorer'daki Import düğmesi veya dosya
  sürükleyip bırakarak önce `assets/` altına import edilmelidir. Yerleşik
  primitive referansları bunun tek istisnasıdır. Project Explorer asset'leri
  All, Model, Texture, HDR ve Audio kategorilerine göre filtreler. OpenEXR
  (`.exr`) henüz desteklenmez. HDR asset atanmadığında yerleşik prosedürel
  skybox kullanılır;
  Scene Settings'ten gece/gündüz, şafak, gün doğumu/batımı ve tam gün döngüsü
  seçilebilir, döngü süresi ile bulut hızı ayarlanabilir. Bulutlar ve yıldızlar
  ayrı ayrı açılıp kapatılır. Prosedürel bulutlar eğri atmosfer katmanına
  izdüşürülür; ufka yaklaşırken yüksek frekansları ve görünürlüğü yumuşakça
  azaltılır, Engine görünümünde sert kenarlı ek bulut katmanı kullanılmaz.
  Equirectangular Radiance `.hdr` dosyası
  Scene Settings'ten atanabilir veya Project Explorer'dan viewport'a
  bırakılarak sahneye özel skybox olarak gösterilebilir; kamera yönünü izler
  ve sahne exposure/tone mapping ayarlarını kullanır. Bu arka plan çizimidir,
  henüz image-based lighting değildir. Float HDR render target, bloom ve
  realtime shadow map tamamlanmadan sistemi tam HDR rendering hattı olarak
  değerlendirme. Baked lightmap üretimi daha sonraki ayrı aşamadır.
- Test kapısı: aynı asset'i kullanan birden çok entity gereksiz tekrar
  yükleme yapmaz; eksik/bozuk model, texture veya glTF referansı IDE/engine
  logunda görünür.

### 3. IDE–engine dikey dilimi — Kısmi

- IDE Project menüsündeki **Open Engine** ile engine sürecini başlatıp
  `project.gcdata`'yı açar; **Stop Process** süreci durdurur. Başlatma ve
  engine hata çıktısı IDE output panelinde görünür. Bu ilk süreç dilimidir;
  iki yönlü scene iletişimi henüz yoktur.
- Engine viewport'u sahne bounds'larına göre ilk kez kadraja alır. Orta tuşla
  orbit, Shift+orta tuşla pan, tekerlekle zoom yapılır. `P`, FPS başlangıç
  işaretçisini 3D cursor konumuna (cursor yoksa kamera odağına) koyup
  `project.gcdata`'ya kaydeder. Viewport'ta sağ tık 3D cursor'ı koyar,
  Shift+sağ tık taşır; playtest cursor varsa onun konumundan başlar. Tam
  transform gizmo'su henüz yoktur. `Shift+S` menüsü seçili node'u cursor'a veya
  world origin'e, cursor'ı seçili node'a veya world origin'e taşır.
- İlk Godot-benzeri dock düzeni: solda seçilebilir Scene Tree, hazır 3D
  primitive ekleme ve silme; sağda Inspector, Signals ve Settings sekmeleri bulunur.
  Orta viewport üstünde `Main` ve `scenes/` altındaki `.gclscene` dosyaları
  sekme olarak açılır; `+` yeni sahne dosyası oluşturur. Sekme şeridinin
  arka planı pencerenin tamamı boyunca uzanır, sekmeler orta viewport alanında
  kalır. Mesh tıklaması viewport'tan entity seçer.
  3D viewport'ta seçili nesne açık mor konturla vurgulanır.
  Resizable pencere ve varsayılan 28 px GNU FreeMono UI/Purple tema kullanılır;
  toolbar'daki Settings düğmesi sağ Inspector'ın Settings sekmesini açar.
  Dark/Purple/Orange/Blue tema paletleri ve font boyutu ayarı vardır.
  Scene Tree satırına tıklanınca klavye odağı görünür hale gelir; Up/Down,
  Home/End ile seçim, F2 ile yeniden adlandırma ve Delete ile silme yapılır.
  Inspector, Signals ve Settings gövdesinde renkli kategoriler kullanılır;
  Transform Position/Rotation/Scale satırları ayrı X/Y/Z alanlarıyla
  düzenlenir; eksen adları kutulu, renk kodlu ve Inspector metin ölçeğiyle
  uyumludur; Inspector metinleri açık beyaz kontrastta gösterilir. İçerik clip
  edilir, tekerlek ve dikey scrollbar ile kaydırılır;
  panel dışındaki tıklamalar içerik kontrollerine ulaşmaz.
  Inspector'dan seçili node adı, görünürlüğü, Transform ve tek FPS Player'ın
  etkinliği/kamera türü düzenlenip ilgili sahne dosyasına kaydedilebilir;
  kamera dropdown'u tema arka planıyla opak açılır ve açıkken Inspector'daki
  alttaki kontroller tıklama almaz;
  Static Model alanı
  yalnızca bu component node'da varsa gösterilir.
  Signals sekmesi yalnızca placeholder'dır; sinyal bağlama/emit sistemi yoktur.
  Settings, Project / Lighting / Viewport alt sekmelerine ayrılır. Tema, font,
  60 FPS kilidi, oyun penceresi ve render boyutu `project.gcdata`'ya kaydedilir.
  Oyun penceresi ve render çözünürlüğü ayrı uygulanır; playtest render target'ı
  render boyutunu kullanır. Grid ve orbit hassasiyeti oturumluk kalır; orbit
  slider'ı geniş satırda ve sayısal değer göstergesiyle çizilir.
- Scene Tree'de 2D Canvas ve 3D Scene görünümleri ayrıdır. 2D görünümü render
  çözünürlüğü/aspect ratio'yu temsil eden ortalanmış grid canvas'ı gösterir;
  canvas arka planı FPS başlangıç işaretçisinin kamera açısından render edilir
  (işaretçi yoksa editor view kullanılır). 2D UI node veri modeli ve canvas'a
  nesne yerleştirme henüz yoktur.
- Sonraki dilimde IPC protokolü sürümlü, yerel ve batch/delta odaklı olmalı.
- UI'nin sonraki dilimi: dock boyutlandırma/taşıma, node silme, component
  ekleme/çıkarma, kalıcı dock/selection tercihleri ve
  translate/rotate/scale gizmo. Değişiklik `project.gcdata`'ya kaydolur ve açık engine sahnesinde
  yeniden yüklemeden görünür.
- GCL kodu çalıştırma/hot-reload komutları engine host'a gider; GCL runtime
  sahneye kalıcı ID üzerinden erişir. UI thread render döngüsünü beklemez.
- Test kapısı: IDE'de bir entity ekle/transform değiştir/kaydet/kapat/aç;
  sonuç aynı sahne olarak gelir ve engine'e gönderilen delta doğrulanır.

### 4. Otomatik FPS başlangıcı ve kişiselleştirilebilir loading screen — Kısmi

- Her sahnede tek bir özel FPS Player bulunur; yeni projeye otomatik eklenir,
  eski sahneler engine'de açıldığında eksikse oluşturulup kaydedilir. Bu
  nesnenin `fps_player.enabled` ayarı Inspector'dan kapatılabilir; diğer
  objelerde FPS Player etiketi gösterilmez. Kamera türleri Default Camera,
  FPS Camera ve Action Camera 3D'dir; Action Camera 3D oyuncuyu üçüncü şahıs
  görünümünde takip eder. `F5` etkin oyuncuda 3D cursor varsa oradan, yoksa
  işaretli Transform'dan playtest başlatır; Default Camera/devre dışı modunda
  editör kamerası kullanılır. FPS/Action modlarında WASD ve mouse-look/orbit
  vardır. Playtest'te gravity (9.8), Space ile zıplama ve sahne mesh'lerine
  karşı capsule tabanlı çok adımlı yatay/zemin çarpışması uygulanır (triangle
  resolve); mesh olmayan boş sahnede y=0 zemin korunur. Bu hâlâ tam fizik
  motoru değildir; eğim/step/pushout davranışı daha da sertleştirilmeli.
  Playtest'te F5 veya Escape editöre döner; editör modundaki Escape
  engine'i kapatır.

- IDE'de yeni 3D proje seçilince otomatik bir FPS Player entity, kamera ve
  temel hareket kontrolcüsü oluştur. Bu varsayılan oyun başlangıcıdır; ilk
  sürümde silah/iskelet düzenleyicisi veya gelişmiş karakter fiziği değildir.
- Loading screen varsayılan olarak proje adını ve proje ikonunu kullanır.
  `project.gcdata` içindeki `game_settings` üzerinden isteğe bağlı
  `loading_title`, `loading_background_asset` ve `loading_tip` alanları artık
  kaydedilebilir; bu alanları kullanan loading screen UI/runtime ve yükleme
  aşaması/ilerleme gösterimi henüz tamamlanmadı.
- GCL ana thread'i worker mesajlarını kontrollü bir frame/tick noktasında
  tüketir. Lua/Python API'si typed mesaj veya kanal üzerinden veri gönderir;
  kuyruk dolması, worker hatası, durdurma ve kapanış açıkça yönetilir.
  Python GIL'i ve Lua state sahipliği korunur; interpreter nesneleri thread'ler
  arasında paylaşılmaz.
- Mevcut süreçli `Embed.Run` ve ayrı Raylib pencereleri geriye uyumlu kalır;
  yeni worker-thread modu render/GPU çağrısı yapmaz.
- Test kapısı: yeni 3D proje Player ile açılır; Lua ve Python worker'ları
  asenkron değer gönderirken GCL frame loop çalışmayı sürdürür; worker
  kapatıldığında kaynaklar temizlenir.

### 5. Performans: görünürlük, chunk ve ölçüme dayalı iyileştirme — Başlanmadı

- Önce profiler ile CPU/GPU darboğazını ölç; asset cache, materyale göre
  sıralama ve uygun static batching'i ölçüm sonuçlarına göre uygula.
- İlk culling **frustum culling** olur. Ardından statik dünya için chunk/
  spatial partition eklenir; chunk sınırları ve bounds sahne verisinden
  türetilir, elle senkronize edilen ikinci bir truth olmaz.
- **Occlusion culling** frustum culling ve chunk sistemi ölçüldükten sonra
  eklenir; görünürlük sonucu yanlışsa sahne objelerini kaybettirmemeli ve
  culling maliyeti kazancından yüksekse devre dışı bırakılabilmelidir.
- Geniş sahne için arka plan asset yükleme/streaming, bellek ve render
  istatistikleri eklenir. Optimizasyonlar referans sahnede önce/sonra
  ölçülmeden kabul edilmez.

### 6. Daha sonra: tam fizik collision ve düzenlenebilir FPS karakteri — Kısmi

- Engine playtest'te capsule tabanlı çok adımlı mesh çarpışması ve gravity var.
  Sıradaki iş, bunu daha sağlam swept/step/slope/pushout davranışıyla
  güçlendirip, GCL runtime'daki `RaylibSimpleCollision` davranışıyla
  tutarlı hâle getirmektir. Collision layer/mask ve collider ayarları ECS'ye
  eklenmelidir; fizik backend'i gereksinimler ölçüldükten sonra seçilir.
- FPS Player'ı editörde değiştirilebilir yap: karakter modeli, kamera ve
  attachment/socket noktaları. Silahı GCL kodunda el ile koordinatlayıp
  tekrar tekrar denemek yerine viewport gizmo'suyla ele/karaktere bağla.
- İskelet animasyonu ve rig editor ancak seçilen karakter asset formatı bunu
  gerektiriyorsa bu aşamaya girer; ilk statik model renderer'ını buna göre
  gereksiz yere karmaşıklaştırma.

## FPS demo'yu kaldırma koşulu

`examples/fps_first_demo` yeni sistem çalışana kadar korunur. Silme/taşıma
ancak yeni proje akışı `project.gcdata`'dan sahne yükleyip FPS Player'ı,
statik modelleri, texture/material'ları ve temel runtime döngüsünü çalıştırdıktan;
IDE değişiklikleri engine'e aktarılıp kaydedildikten sonra yapılır. Demo'daki
yerel kullanıcı değişiklikleri ayrıca korunur veya bilinçli şekilde taşınır.

## Mevcut başlangıç noktası

Generational ECS handle'ları, packed Transform store'u, kalıcı entity ID'leri
ve `project.gcdata` ECS JSON load/save katmanı mevcut. Scene API'si artık
entity oluşturma/silme, Transform güncelleme, `static_model.asset` değiştirme
ve mesh material override'larını yönetmeyi de destekler; mutasyonlar JSON'a
round-trip edilebilir. Scene katmanı mevcut proje alanlarını korur, girişleri
doğrular ve dosyayı atomik biçimde kaydeder. Ayrı `gcl-engine` executable'ı scene'i açıp
Transform ile konumlandırılmış statik modelleri ve Cube, Sphere, Cylinder,
Plane, Cone gibi yerleşik primitive mesh'leri göstermeye hazırdır; bundled
Raylib config OBJ, glTF ve Radiance HDR image loader'larını etkinleştirir.
Build ve headless CLI
smoke testleri geçti; gerçek pencere/asset görsel testi henüz doğrulanmadı.
IDE Project menüsünden **Open Engine** ile `gcl-engine` sürecini
başlatma/durdurma, `project.gcdata`
açma ve süreç çıktısını gösterme artık mevcut. Terminalden de
`gcl -engine project.gcdata` komutu aynı engine'i başlatır. Engine runtime
world'e bağlama, IDE IPC, command buffer/dirty değişiklikleri, ek PBR texture
kanalları, transform gizmo ve dock yönetimi tamamlanmadı. Engine penceresi
boyutlandırılabilir ve GNU FreeMono kullanır. Scene Tree'de 2D Canvas/3D Scene
görünümleri ayrıdır; 2D modunda FPS başlangıç noktasının kamera açısından
render çözünürlüğüne göre ölçeklenen grid canvas preview gösterilir
(2D UI node ekleme henüz yoktur). 3D modunda Scene
Tree'den seçim/hazır primitive ekleme, Inspector'dan node adı, Visible, Transform ve FPS
start düzenleme, placeholder Signals sekmesi ve Settings'te kalıcı font, tema,
oyun penceresi ve render boyutu vardır. Grid/orbit tercihleri oturumluk kalır.
Playtest ayrı pencere ve render boyutlarını uygular. `P` başlangıç işaretçisini
kaydeder; `F5` ve playtest içindeki Escape editöre döner, editör içindeki
Escape engine'i kapatır. Scene marker round-trip ve duplicate-marker reddi otomatik testlidir;
UI'nin gerçek görsel/etkileşim testi henüz doğrulanmadı. Yerleşik primitive
mesh'lerde Inspector HDR Material bölümü base color, metallic, roughness,
emission ve Project Explorer'dan texture asset seçimini içerir; bunlar
`project.gcdata`'ya `mesh_material` component'i olarak kaydedilir. Radiance
`.hdr` texture float RGB olarak okunup albedo olarak shader'a verilir; OpenEXR,
float HDR framebuffer ve bloom ayrı eksiklerdir. Directional sun işareti dünya
koordinatında sabittir; kamera hareketiyle taşınmaz. Sonraki dilim dock
yerleşimini kalıcılaştırmak, 2D node/anchor modelini eklemek,
entity/component düzenlemeyi genişletmek ve sürümlü yerel IPC üzerinden
delta'ları IDE ile paylaşmaktır; `fps_first_demo`
şu an migration kaynağıdır, silinecek örnek değildir.
