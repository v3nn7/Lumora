# Lumora: plan rozwoju

Stan na 2026-11-06 (wersja 0.1.0-beta.3). Plan obejmuje wszystko, czego silnikowi brakuje do
robienia gier, poza nowymi platformami natywnymi (macOS, Android, konsole). Web wchodzi.

Każdy punkt ma: **co**, **gdzie** (pliki), **jak** (podejście, co wykorzystać ponownie),
**sprawdzenie** i **rozmiar** (S: dni, M: tydzień, L: kilka tygodni, XL: miesiąc+).
Każdy punkt to osobny commit (lub kilka) z testami; wydania po każdej fazie.

---

## Faza 0: fundamenty (blokują resztę)

### 0.1 Compute i zapisywalne obrazy w render graphie (M): zrobione
Dziś nie ma ani jednego przebiegu compute ani obrazu do zapisu z shadera. Bez tego nie powstaną
TAA, VSM na GPU, mgła wolumetryczna, GI, cząsteczki na GPU ani streaming tekstur.
- **Gdzie:** `engine/renderer/RenderGraph.{hpp,cpp}`, `Gpu.hpp` (PipelineDesc, ShaderLibrary),
  `cmake/LumoraShaders.cmake` (etap `comp`), `TransientImagePool.cpp` (flaga UAV, mipy).
- **Jak:** `addComputePass`, `ImageUsage::Storage`, bufory w grafie (`createBuffer`, `readBuffer`
  z odczytem na CPU po N klatkach), `createComputePipeline` w `RenderContext`.
- **Sprawdzenie:** testy grafu (bariery, kolejność), test GPU: compute wypełnia obraz, render go czyta.

### 0.2 Prędkości i poprzednie macierze (S): zrobione
- **Gdzie:** `GpuTypes.hpp` (`FrameConstants::prevViewProjection`, `jitter`; `GpuObject::prevWorld`),
  `SceneRenderer.cpp` (pamięć poprzednich macierzy per obiekt, po kluczu encji jak w VSM),
  `depth.hlsl` (drugi cel: RG16F velocity).
- **Sprawdzenie:** test: obiekt przesunięty o 1 m daje oczekiwaną prędkość w pikselach.

### 0.3 Odpięcie Vulkana od wspólnego kodu (M)
- **Stan: zrobione w zakresie potrzebnym D3D12.** `GraphicsBackend` w `RenderContext` (caps, pamięć,
  bindless, layouty, `ShaderLibrary` z `.spv`/`.dxil`), `PresentTarget` z HWND. `VkExtent2D` i
  `rhi::VulkanError` zostały jako zwykłe typy we wspólnym kodzie.
Przygotowanie pod D3D12 i WebGPU.
- **Gdzie:** `Renderer.cpp` (`PresentTarget` z `VkSurfaceKHR`), `SceneRenderer::build`
  (`VkExtent2D`), `rhi::VulkanError` w kodzie wspólnym, nagłówki Vulkana w `TransientImagePool`,
  `FrameResources`, `GpuProfiler`, `EnvironmentCache`, `TextureCache.hpp`; `ShaderLibrary` (tylko `.spv`).
- **Jak:** własne typy `rhi::Extent`, `rhi::Format`, `rhi::GpuError`; Vulkan tylko w `renderer/vulkan/`.

### 0.4 Poprawka uploadu formatów blokowych (S): zrobione
- **Stan: zrobione.** `RenderContext::createTexture` liczy pitch w blokach
  `((w + info.blockSize - 1) / info.blockSize) * info.bytesPerBlock` (poprawnie dla BC1/BC5/BC7/ASTC).

---

## Faza 1: obraz

### 1.1 TAA (M): zrobione, z upscalingiem (TAAU)
- **Jak:** jitter projekcji (Halton 2,3), historia jako obraz trwały (jak pula VSM), odrzucanie
  przez przycięcie do sąsiedztwa w YCoCg, wyostrzenie; przebieg między cząsteczkami a DoF.
  FXAA zostaje jako opcja „szybka”.
- **TAAU:** `RenderSettings::renderScale` (0,5-1): scena do TAA w mniejszej rozdzielczości, TAA
  składa piksel wyjścia z próbek wokół niego (Gauss odległości), więcej faz jittera (do 32);
  po TAA (DoF, rozmycie ruchu, ekspozycja, bloom, FXAA, HUD) w rozdzielczości wyjścia
  (`FrameConstants::outputSize`). Edytor: View > Viewport Resolution; gracz: jakość Low 60%,
  Medium 80%.
- **Skutek:** koniec migotania liści, cienkich krawędzi i ikon; gładkie wycięcia alfy.
- **Sprawdzenie:** render statycznej sceny w N klatkach zbiega się do obrazu supersamplingu;
  test duchów: obiekt w ruchu nie zostawia smugi > 2 px.

### 1.2 Prawdziwa przezroczystość (M): zrobione (bez załamania, które przechodzi do 2.3)
- **Stan:** `MeshRenderer.opacity` < 1 albo glTF BLEND z częściową alfą (współczynnik < 1 lub mapa,
  w której ponad 30% widocznych tekseli jest pośrednich) daje przebieg „Transparent”; BLEND z alfą
  0/1 (karty liści) zostaje wycięty. Cień rzucają tylko powierzchnie z mapą (albo grafem):
  wycięty tam, gdzie krycie × alfa < 0,5 (liście BLEND z miękkimi krawędziami); szkło bez mapy
  i z transmisją cienia nie rzuca. Bez AO.
- **Gdzie:** nowy przebieg „Transparent” po `Water`, przed `Particles`; `BlendMode::Alpha`
  (już jest), `readDepth` jak cząsteczki; sortowanie od tyłu po środku obiektu.
- **Jak:** Mesh Renderer: tryb Opaque / Cut-out / Transparent; glTF BLEND przestaje być wycinany.
  Oświetlenie i cienie jak w Opaque (ten sam `mesh.hlsl` z wariantem). Szkło z załamaniem:
  kopia sceny przed przebiegiem i próbkowanie z przesunięciem (KHR_materials_transmission).
- **Sprawdzenie:** test GPU: półprzezroczysta płyta przed czerwonym tłem daje mieszany kolor;
  dwie płyty w złej kolejności w scenie dają poprawny wynik po sortowaniu.

### 1.3 Odbicia: SSR i sondy (L), zależy od 0.1
- **Stan SSR: zrobione.** Marsz liniowy w przestrzeni ekranu (40 kroków + 6 bisekcji) zamiast hi-Z,
  promienie GGX z TAA, przestrzenny resolve między sąsiadami. Hi-Z zostaje jako optymalizacja.
- **Stan sond: zrobione.** `ReflectionProbe` (pudełko, blend na zewnątrz, box projection),
  Lighting > Bake Reflection Probes, `Saved/Probes/*.hdr` przez `EnvironmentCache`; do 8 sond na
  klatkę. Woda: sondy + własny marsz w przestrzeni ekranu. Sondy dają tylko odbicia, światło
  rozproszone przyjdzie z 1.4.
- **SSR:** hi-Z z głębi (compute), marsz promienia w przestrzeni ekranu, mieszanie z IBL po szorstkości.
- **Sondy odbić:** komponent `ReflectionProbe` (pudełko wpływu, paralaksa), przechwycenie
  6 widoków sceny w edytorze, prefiltracja istniejącym `EnvironmentMap.cpp::prefilterEnvironment`,
  zapis do `Saved/`; shader wybiera najbliższą sondę zamiast jednego globalnego nieba.
- **Woda:** dziś odbija tylko gradient nieba, dostanie SSR i sondy.

### 1.4 Globalne oświetlenie: wolumen sond (L), zależy od 1.3
- **Stan: zrobione.** `LightProbeVolume`, Lighting > Bake Light Probes (postęp, anulowanie, cofanie),
  `Saved/Probes/*.lpv`, tekstura 3D przez bindless (`gVolumes`), do 4 wolumenów na klatkę.
  Brakuje: wykrywania sond w ścianach (przecieki ciemności) i szybszego wypalania (6 renderów na sondę).
- **Jak:** komponent `LightProbeVolume` (siatka), wypalanie w edytorze: dla każdej sondy render
  sześcianu niskiej rozdzielczości i rzut na SH9 (kod SH już jest w `EnvironmentMap.cpp`),
  zapis do tekstury 3D; shader interpoluje trójliniowo. Wypalanie wielokrotne daje odbicia światła.
  Lightmapy pominięte (wolumen sond pasuje do świateł dynamicznych i obiektów w ruchu).
- **Sprawdzenie:** czerwona ściana farbuje białą podłogę obok; test liczb SH na prostej scenie.

### 1.5 Mgła wolumetryczna i chmury (L), zależy od 0.1
- **Stan: zrobione.** Froksele 8×8 px × 64 plastry (kwadratowo w głąb), wstrzyknięcie (słońce z cieniem
  kaskad/VSM, światła z siatki, niebo, wolumeny sond), całkowanie, `applyFog` w opaque/przezroczystych/
  wodzie/niebie; dalej mgła analityczna. Chmury: warstwa raymarchingu z szumem wartości w `sky.hlsl`.
  Brakuje: reprojekcji czasowej objętości (dziś tylko jitter + TAA), cieni chmur na ziemi.
- **Mgła:** froxele (np. 160×90×64), compute: rozpraszanie słońca z cieniem VSM i świateł lokalnych,
  całkowanie wzdłuż promienia; zastępuje dzisiejszą analityczną mgłę `fogParams` (z opcją zachowania).
  Promienie słońca (`SunShafts`) wynikną same.
- **Chmury:** warstwa raymarchingu w `sky.hlsl` z szumem 3D, ustawienia w środowisku sceny.

### 1.6 VSM sterowany przez GPU i cienie świateł lokalnych (L), zależy od 0.1
- **Stan: zrobione inaczej niż w planie dla świateł lokalnych.** Sun VSM: `vsm_mark.hlsl` oznacza strony
  z głębi, odczyt po 2 klatkach (tylko dla tej samej kamery, nie przy capture), 2 najgrubsze poziomy
  nadal z frustum. Światła lokalne: zamiast wirtualnych map trwały atlas 8x8 (64 kafle, do 10 świateł
  punktowych) ze stałym przydziałem kafli na światło i cache zawartości; prawdziwe wirtualne mapy
  lokalne zostają na później.
- **Jak:** compute oznacza strony z bufora głębi (tylko widoczne powierzchnie), odczyt na CPU z
  opóźnieniem 1-2 klatek, reszta jak dziś w `VirtualShadowMap.cpp` (pula, LRU, unieważnianie).
  Światła punktowe i reflektory: osobne wirtualne mapy zamiast atlasu 16 kafli.

### 1.7 Kompresja i streaming tekstur (L), zależy od 0.4
- **Stan: zrobione.** `stb_dxt`: BC1 (dane), BC5 (normalne,
  z odtwarzane w shaderze); cache `Saved/TextureCache/*.ltex`. Streaming: mipy od rozmiaru na ekranie,
  start z ≤256 texeli, ≤48 MB wgrywania na klatkę, budżet 1,5 GB (zrzucanie nieużywanych, potem
  najdrobniejszych mipów). Kolor: BC7 (bc7enc z bc7enc_rdo, 45 dB zamiast 38,5 dB BC1 na zdjęciu;
  w eksporcie gotowe przez cooking). Bezczynne łańcuchy mipów z dysku są automatycznie zwalniane
  z RAM po skonfigurowanej liczbie klatek (`setRamReleaseIdleFrames`, domyślnie 60), zachowując
  lekkie metadane rozmiarów do budżetowania VRAM (`cpuCacheBytes` w `TextureCache::Stats`) i
  asynchroniczne doładowanie z dysku przez `JobSystem` przy powrocie do większej szczegółowości.
- **Kompresja:** BC7 (kolor), BC5 (normalne), BC4 (maski) kodowane przy imporcie do pamięci
  podręcznej w `Saved/`, plus wczytywanie KTX2/Basis (2.1). Na webie: transkodowanie Basis.
- **Streaming:** mipy dociągane według odległości i rozmiaru na ekranie, budżet VRAM, wyrzucanie
  nieużywanych (`TextureCache.cpp` dziś trzyma wszystko do końca).

### 1.8 Backend D3D12 (L), zależy od 0.3
- **Stan: napisany, nieprzetestowany na Windows.** `d3d12/D3D12Context` (adapter DXGI lub WARP, urządzenie,
  kolejka, swapchain flip-model), rejestry D3D12 w shaderach (`DX_REGISTER`, tylko DXIL), DXIL przez
  `dxc` w CMake, wybór w Hubie / `--backend` / `LUMORA_BACKEND`. Opcja `LUMORA_WITH_D3D12` domyślnie OFF,
  dopóki job CI `windows-d3d12` (testy renderera na WARP) nie przejdzie. Kod sprawdzony lokalnie tylko
  kompilatorem mingw (składnia); shadery DXIL jeszcze nie kompilowane.
- **Jak:** `NVRHI_WITH_DX12 ON`, kompilacja DXC do DXIL obok SPIR-V (atrybuty `[[vk::...]]` za makrami),
  wybór backendu w `RenderContext`, wybór w ustawieniach (Vulkan zostaje domyślny).
- **Sprawdzenie:** zestaw testów `RendererTest` na obu backendach w CI (Windows).

### 1.9 Pozostałe ulepszenia obrazu (M)
- **Stan: zrobione** poza bloomem: rozmycie ruchu, automatyczna ekspozycja, cienie kontaktowe, GTAO
  (w miejscu SSAO). Bloom już jest łańcuchem downsample/upsample z ważeniem energii; bez zmian.
Rozmycie ruchu (z prędkości), automatyczna ekspozycja (histogram, compute), lepszy bloom
(fizyczny), cienie kontaktowe w przestrzeni ekranu, SSAO zastąpione GTAO.

---

## Faza 2: zasoby i materiały

### 2.1 Formaty obrazów: KTX2/Basis, WebP, EXR (M)
- **Stan: zrobione.** `decodeImage` rozpoznaje WebP (libwebp 1.6.0, tylko dekoder) i KTX2 z Basis
  ETC1S/UASTC (transkoder Basis Universal 2.50 z zstd, najwyższy poziom do RGBA8, potem jak każda
  tekstura: mipy i BC w `TextureCache`). `loadHdrFile` czyta też OpenEXR (tinyexr 1.0.13, wspólny
  miniz z instalatorem). glTF: `EXT_texture_webp`, `KHR_texture_basisu` (gdy brak obrazu PNG/JPEG).
  Edytor: filtry plików, miniatury WebP/KTX2 przez dekodery silnika. Brakuje: KTX2 HDR (UASTC HDR)
  i transkodowania KTX2 prosto do BC (dziś przez RGBA8 i ponowne kodowanie).
- **Gdzie:** `engine/assets/Image.cpp` (`decodeImage`), `GltfImporter.cpp` (`imageIndexOf`
  dziś pomija KTX2/WebP z ostrzeżeniem), `KHR_texture_basisu`, `EXT_texture_webp`.
- **Biblioteki:** libwebp (BSD), basis_universal transcoder (Apache-2.0), tinyexr (BSD).

### 2.2 Import OBJ i FBX (M)
- **Stan: zrobione.** Oba formaty przez ufbx 0.23.1 (czyta też OBJ z `.mtl`, więc bez tinyobjloadera):
  `FbxImporter.cpp` wypełnia `ImportedModel` jak glTF (siatki dzielone per materiał, węzły, skiny z
  `geometry_to_bone` jako inverse bind, stosy animacji wypiekane do kluczy liniowych 30/s). Osie na
  +Y (korzeń z obrotem, gdy plik ma Z w górę), jednostki w `unitScale` (FBX w cm: 0,01). Tekstury
  osadzone albo szukane obok modelu (ścieżki z cudzego dysku po nazwie). Wspólne `finalizeImportedModel`
  (alfa, przezroczystość, granice), `importModel`/`modelDependencies` wybierają format; import kopiuje
  `.mtl` i mapy, sesja współpracy dociąga je od hosta. Brakuje: osobnych map roughness/metalness
  (FBX), materiałów per instancja węzła, morph targetów.
- **Gdzie:** `engine/assets/AssetImport.cpp` (`isModelFile` dziś tylko .glb/.gltf), nowe
  `ObjImporter.cpp` i `FbxImporter.cpp` wypełniające ten sam `ImportedModel`.
- **Biblioteki:** tinyobjloader (MIT), ufbx (MIT, jeden plik; materiały, szkielety, animacje).
- **Sprawdzenie:** testy importu z małych plików w `tests/data`; jednostki FBX (cm) jak dla SketchUpa.

### 2.3 Rozszerzenia glTF (M)
- **Stan: zrobione.** `KHR_texture_transform` (jedna
  transformacja na materiał, z mapy base colour), `KHR_materials_ior`, `specular`, `clearcoat`
  (druga warstwa GGX na normalnej geometrii), `sheen` (Charlie + Neubelt, przybliżone albedo),
  `transmission` + `volume` (kopia sceny przed przebiegiem Transparent, załamany promień przez
  grubość, rozmycie po szorstkości, pochłanianie Beera), `emissive_strength`. Nowe pola w
  `GpuObject` (6 x vec4). Czytane są współczynniki; mapy rozszerzeń (np. `clearcoatTexture`) jeszcze nie.
- Drugi zestaw UV: `Vertex::uv1` (wierzchołek 56 B), `TEXCOORD_1`, bity `uv1Maps` per mapa (mapa normalnych
  na UV1 używa stycznych z UV0). Morph targets: `MeshData::morphs` (pozycje, normalne, styczne), wagi
  siatki i węzła, kanał animacji `weights`, `MorphWeightsComponent` (zapisywany ze sceną, pisany przez
  animator), deformacja na CPU do wspólnego bufora klatki (bez instancjonowania i LOD dla takich
  obiektów; działa razem ze skinningiem). FBX: blend shapes jako morph targets (bez ich animacji).
`KHR_texture_transform`, `KHR_materials_clearcoat`, `sheen`, `specular`, `ior`, `transmission`
i `volume` (z 1.2), drugi zestaw UV, morph targets (dziś pomijane). Nowe pola w `GpuObject`
(bufor rozszerzeń materiałów zamiast wpychania w `surface`).

### 2.4 Materiały .lmat na równi z glTF (S)
- **Stan: zrobione.** `.lmat` ma mapę okluzji i siłę mapy normalnych, tryb alfy (nieprzezroczysty,
  wycięty, przezroczysty) z progiem i krycie, dwustronność, kafelkowanie/przesunięcie/obrót UV oraz
  pola rozszerzeń (IOR, specular, clear coat, sheen, transmisja, objętość). Materiał zastępuje
  wszystko: ustawienia Mesh Renderera i materiał modelu. Stare pliki czytają się bez zmian (brakujące
  pola = domyślne). Edytor: pola w grupach (Surface, Maps, Layers, Glass) i podgląd na kuli
  odświeżany po zmianach (ten sam renderer co miniatury).
`engine/assets/Material.cpp` nie ma okluzji, trybu alfy, dwustronności ani rozszerzeń; edytor
`MaterialEditor.cpp` dostaje te pola i podgląd na kuli.

### 2.5 Edytor materiałów w węzłach (L), zależy od 2.3
- **Stan: zrobione, inną drogą niż w planie.** Graf (`.lmgraph`, ten sam JSON co skrypty wizualne)
  kompiluje się (`MaterialGraph.cpp`) do programu w teksturze RGBA32F, który jeden interpreter
  (`shaders/material_graph.hlsli`, 32 rejestry float4, do 256 instrukcji, 8 tekstur) wykonuje we
  wszystkich przebiegach: powierzchnia w `mesh.hlsl`, alfa w maskowanej głębi i cieniach, przesunięcie
  wierzchołków (wiatr) w każdym VS. Zmiany widać od razu, bez kompilatora shaderów w edytorze i bez
  osobnych potoków; działa tak samo na D3D12 i potem na webie. Generowanie HLSL z tego samego grafu
  dla gotowej gry (szybsze shadery) zostaje jako optymalizacja na później.
- Węzły: wejścia (UV, UV 2, pozycje, normalna, widok, czas), stałe, tekstury (kolor, dane, mapa
  normalnych), Tiling & Offset, Panner, matematyka, Split/Combine, Blend Layers, Fresnel, Slope Mask,
  Noise, Wind, Material Output (z trybem alfy, progiem i dwustronnością). Edytor: `GraphEditorPanel`
  w trybie materiału (dok „Material Graph”), zapis sam po zmianie, błędy kompilacji i podgląd kuli
  obok płótna; Content Browser: New > Material Graph, przeciąganie na obiekty jak `.lmat`.
- **Ograniczenia:** program wierzchołków widzi tylko pozycje i czas (żeby każdy przebieg liczył to samo),
  tekstury czyta tam najbliższym tekselem (glslang psuje samplery w VS); ruch od wiatru nie trafia do
  wektorów ruchu (TAA), a obiekty z wiatrem przerysowują cienie co klatkę.
- **Jak:** front na istniejącym `GraphEditorPanel` (płótno, cofanie, schowek, komentarze już są);
  węzły: tekstury, UV i kafelkowanie, mieszanie warstw, maski, kolor, matematyka, czas, wiatr
  dla roślinności. Graf kompiluje się do fragmentu HLSL wstawianego w `mesh.hlsl` jako wariant;
  kompilator shaderów (shaderc/glslc) jedzie z edytorem, gra dostaje gotowe `.spv`.
- **Sprawdzenie:** graf „tekstura × kolor” daje ten sam obraz co .lmat z tymi ustawieniami.

---

## Faza 3: gameplay i narzędzia

### 3.1 UI gry (L)
- **Stan: zrobione.** Obrazki w HUD (tekstury projektu, paczki według tekstury), tekst z pól
  odległości SDF tworzonych na żądanie (wbudowany DejaVu Sans: łacina z rozszerzeniami, greka,
  cyrylica; czcionki projektu .ttf/.otf; brakujące znaki z wbudowanej), przycinanie w HUD.
  Dokumenty UI `.lui` (`runtime/UiDocument`, `UiScreens`): drzewo widżetów z kotwicami, kolumnami,
  wierszami, siatką, przewijaniem i tekstami `@klucz` z lokalizacji; skrypty (Lua i grafy wizualne)
  otwierają je i pytają o widżety po nazwie, z **gorącym przeładowaniem (hot-reload)** otwartych
  ekranów `.lui` po zapisie (`UiScreens::reload` / `reloadModified`, spięte z `EditorWindow` i
  `ScriptRunner`). Rozbudowany Edytor UI (`UiEditorPanel`): przeciągana paleta widżetów,
  wyszukiwalne drzewo z przełącznikami widoczności, 8 uchwytów skalowania, zoom/pan, przyciąganie
  do siatki i inteligentne prowadnice wyrównania, wizualny selektor kotwic 3×3 + rozciąganie,
  edycja tekstu w miejscu, szablony UI, pasek wyrównania i tryb interaktywnego podglądu.
  Wiązania: Lua `audioBus`, węzły UI Checkbox / UI Slider, parametry i stan animatora, szyny audio.
  Brakuje: CJK we wbudowanej czcionce (działa z czcionką projektu).
Jest: `runtime/GameUi` (przycisk, pole wyboru, suwak, panel, etykieta, nawigacja padem),
`runtime/GameMenu`. Brakuje:
- **Obrazki** w HUD: `HudCanvas::images` z indeksem tekstury bindless; potok HUD ma już tryb
  kolorowego obrazka (bit1 w `hud.hlsl`, używany przez ikony edytora).
- **Układ:** zakotwiczenia, stosy i siatki, przewijanie; widżety zachowywane (nie tylko immediate).
- **Czcionki:** SDF zamiast jednego atlasu 48 px, więcej zakresów (cyrylica, greka, CJK opcjonalnie),
  własne czcionki z projektu.
- **Edytor UI:** płótno w edytorze z przeciąganiem widżetów, zapis `.lui`.
- **Wiązania:** brakuje Lua dla `audioBus`, węzłów wizualnych dla suwaka, pola wyboru,
  parametrów animatora i szyn audio.

### 3.2 Sieć w grach (XL)
- **Stan: zrobione.** `runtime/net`: gniazdo UDP (IPv4/IPv6, adresy jak w collab, tunele playit),
  transport (uzgadnianie X25519 z hasłem w kluczach, pakiety XChaCha20-Poly1305, potwierdzenia
  z polem bitowym, kanał niezawodny uporządkowany z ponawianiem i zawodny, keep-alive, limit czasu),
  `NetSession` (host autorytatywny: komponent Network Identity, encje sceny dopasowane po UUID,
  spawn/clone hosta odtwarzane u klientów z tymi samymi UUID, właściciel i autorytet, stany ~30/s
  odtwarzane płynnie 0,1 s z tyłu, ciała dynamiczne kinematyczne tam, gdzie nie są symulowane,
  RPC do hosta/wszystkich/pozostałych/właściciela, wartości współdzielone encji i gry, klienci
  idą za zmianą sceny hosta, gracze dołączający później dostają cały stan). Skrypty ABI 6 (C++,
  Lua, węzły): hostGame/joinGame, onRpc, onPlayerJoined/Left, onConnected/Disconnected.
  Player: `--host-game [port]`, `--join-game <adres>`; host bez okna: `--headless --simulate
  <s> --host-game`. Testy: transport (utrata 30%, złe hasło, fałszywe pakiety, rozłączenie) i dwie
  symulacje przez loopback (ruch hosta u klienta, spawn i własność, RPC, wartości, zmiana sceny).
  Brakuje: replikacji innych pól
  komponentów niż Transform (zostają wartości współdzielone), interfejsu w edytorze (gra w edytorze
  jako host lub klient). Przewidywanie po stronie klienta (`ClientPrediction.{hpp,cpp}`), kompresja
  delta stanów i kompensacja opóźnień z cofaniem kapsuł (`LagCompensation.{hpp,cpp}`) zostały
  zrealizowane i podpięte pod `NetSession`.
- **Jak:** moduł `lumora_net` w `runtime/` bez Qt: UDP z kanałami niezawodnym i zawodnym,
  klient-serwer (host w grze), replikacja komponentów (Transform, fizyka, własne pola skryptów)
  z interpolacją, RPC ze skryptów (Lua, węzły, C++). Szyfrowanie: monocypher (już w projekcie),
  ramkowanie z `application/collab/Protocol.cpp` przeniesione na typy std.
  Adresy jak w collab (w tym tunele playit).
- **Sprawdzenie:** test dwóch symulacji w jednym procesie przez loopback: ruch hosta widać u klienta.

### 3.3 Debugger i runtime skryptów (L): zrobione
- **Stan: zrobione (Luau 0.748 + Native CodeGen JIT + Visual Scripting; skrypty C++ usunięte z silnika).**
- **Luau (`runtime/LuaScript`, `CodeEditorPanel`):** migracja z Lua 5.4 na **Luau 0.748** z
  kompilacją natywną (`Luau::CodeGen`, x64/ARM64), sandboxem (`luaL_sandbox`), obsługą `.luau` i
  `.lua` (typy opcjonalne, `continue`, `+=`, interpolacja napisów, natywne `vector`/`buffer`),
  watchdogiem przez `lua_callbacks->interrupt`, hookami kroków debuggera (`debugstep` +
  `lua_singlestep`), pułapkami (<kbd>F9</kbd> / klik), krokowaniem (Continue, Step Over, Step Into,
  Step Out), podglądem zmiennych lokalnych i `self` oraz stosu wywołań.
- **Grafy wizualne (`runtime/VisualScript`, `GraphEditorPanel`):** pułapki na węzłach
  (<kbd>F9</kbd> / menu kontekstowe), złote podświetlenie aktywnego węzła, krokowanie po węzłach
  (Continue, Step Node) i podgląd zmiennych na żywo.
- **Pauza w edytorze (`EditorWindow`):** bezpieczna względem re-entrancy zagnieżdżona pętla
  zdarzeń (`QEventLoop`) z czystym wyjściem przy Stop i ponownym uruchomieniu Play.

### 3.4 Animacja (L): zrobione
- **Stan: zrobione.**
- **Drzewa mieszania 1D/2D (`runtime/AnimatorStateMachine`, `AnimationSystem`):** format `.lanim`
  obsługuje `blendTree` typu `1d` (interpolacja liniowa po progach) i `2d` (ważenie odwrotnością
  kwadratu odległości) z synchronizacją faz klipów.
- **Warstwy i maski kości (`runtime/AnimatorStateMachine`, `AnimationSystem`):** warstwy
  `override` i `additive` definiowane w `.lanim` lub przez API (`setLayer`, `setLayerWeight`,
  `removeLayer`) z rekurencyjnymi maskami poddrzew kości.
- **Root motion (`runtime/AnimationSystem`):** `setRootMotion` / `takeRootMotionDelta` wyciąga
  poziomy ruch korzenia z animacji, kotwiczy kość w miejscu i automatycznie przesuwa `Transform`
  encji.
- **IK i aktywny ragdoll:** solver IK (`runtime/ProceduralIk.{hpp,cpp}`: 2-kościowy, FABRIK z
  ograniczeniami kątowymi, stawianie stóp, look-at) oraz aktywny ragdoll z regulatorami PID
  i kontrolą równowagi (`runtime/ActiveRagdoll.{hpp,cpp}`, spięty z `PhysicsWorld::driveActiveRagdoll`).

### 3.5 Audio (M): zrobione
- **Stan: zrobione.**
- **Akustyka przestrzenna:** `runtime/SpatialAcoustics.{hpp,cpp}` (okluzja przez raycast
  `PhysicsWorld`, efekt Dopplera, strefy pogłosu, filtry `BiquadLowPassFilter` i
  `SchroederReverbDsp` zasilane lock-free przez `SpscRingBuffer` w `AudioWorld`).
- **Strumieniowanie muzyki:** `AudioWorld` automatycznie strumieniuje z dysku (`MA_SOUND_FLAG_STREAM`)
  długie pliki, szynę `AudioBus::Music` oraz źródła z flagą `AudioSourceComponent::stream`
  (sprawdzalne przez `AudioWorld::isStreaming`).

### 3.6 Edytor terenu i roślinności (L): zrobione
- **Stan: zrobione.**
- **Rzeźbienie terenu (`engine/scene/Landscape.{hpp,cpp}`, `LandscapeEditorPanel`):** interaktywne
  narzędzia pędzla 3D w viewporcie (`Raise`, `Lower`, `Smooth`, `Flatten`, `Noise`, `Plateau`) z
  konfigurowalnym promieniem (`[` / `]`), siłą, twardością, inwersją (`Shift`), podglądem na żywo
  60 FPS w pamięci oraz zapisem mapy wysokości do PNG (`saveTerrainHeightmap`).
- **Malowanie warstw terenu (splatmap 4-warstwowy):** `TerrainComponent::splatmap` (RGBA PNG:
  Grass/Rock/Sand/Snow + kolory `sandColor` / `snowColor`) renderowany w czasie rzeczywistym w
  `shaders/mesh.hlsl` i `SceneRendererObjects.cpp` z natychmiastowym odświeżaniem tekstury GPU
  oraz generatorem *Auto-Paint by Slope & Altitude*.
- **Pędzel roślinności (Foliage Brush):** malowanie i wymazywanie instancji na terenie z
  minimalnym odstępem, zakresem skali i limitem nachylenia (`FoliageComponent::paintedFile`,
  format `.lfoliage`) oraz pełnym stosem cofania/ponawiania pociągnięć pędzla (`Undo` / `Redo`).

### 3.7 Cząsteczki na GPU (M): zrobione
- **Stan: zrobione.**
- **Symulacja compute + kolizje z buforem głębi (`engine/renderer/GpuParticles.{hpp,cpp}`,
  `shaders/gpu_particles.hlsl`):** trwałe bufory `RWStructuredBuffer<GpuParticle>` per emiter
  (`ParticleEmitterComponent::gpuSimulation`), emisja i integracja fizyki w `CSSimulate`,
  kolizje w przestrzeni ekranu z odwróconym buforem głębi (estymacja normalnej powierzchni z
  sąsiednich tekseli głębi + odbicie z `bounce`).
- **Sortowanie na GPU i rysowanie pośrednie (`CSBitonicSort`, `CSFinalize`,
  `shaders/particle_gpu.hlsl`):** sortowanie bitoniczne od najdalszych do najbliższych dla
  emiterów Alpha, atomowa kompakcja dla Additive oraz rysowanie billboardów przez `drawIndirect`
  bez odczytu zwrotnego na CPU.

---

## Faza 4: web — zrobione

### 4.1 Gracz bez Qt (L): zrobione
- **Stan: zrobione.** Samodzielny gracz bez zależności od Qt w `player/standalone/`
  (`StandalonePlayer.{hpp,cpp}`, `main.cpp`, target `lumora-player` za opcją
  `LUMORA_BUILD_STANDALONE_PLAYER=ON` lub automatycznie pod Emscripten): obsługa okna/wejścia przez
  **SDL3** na desktopie, **Emscripten HTML5** (`emscripten_set_main_loop_arg`, canvas resize) w
  przeglądarce oraz tryb headless. Testy w `tests/StandalonePlayerTests.cpp`.

### 4.2 Backend WebGPU (XL): zrobione
- **Stan: zrobione.** `GraphicsBackend::WebGPU` (`"webgpu"` / `"wgpu"`), moduł
  `engine/renderer/webgpu/WebGpuContext.{hpp,cpp}` (Dawn / `emdawnwebgpu` za `LUMORA_WITH_WEBGPU=ON`,
  podzbiór z 4-kaskadowymi cieniami, tablicami tekstur, sortowaniem przezroczystości i walidacją WGSL),
  tłumaczenie SPIR-V → WGSL przez **Tint** w `cmake/LumoraShaders.cmake` (`LUMORA_BUILD_WGSL`), oraz
  natywne shadery WGSL (`shaders/webgpu/sky.wgsl`, `pbr.wgsl`, `tonemap.wgsl`). Testy w
  `tests/WebGpuTests.cpp`.

### 4.3 Środowisko web (M): zrobione
- **Stan: zrobione.** `cmake/LumoraEmscripten.cmake` (WebGPU, `ALLOW_MEMORY_GROWTH`, opcjonalne
  `LUMORA_WEB_PTHREADS`, statyczne linkowanie modułów), jednowątkowy tryb `JobSystem` bez
  `__EMSCRIPTEN_PTHREADS__` (`engine/core/JobSystem.cpp`), wyłączenie natywnego JIT `Luau::CodeGen`
  w WebAssembly (`runtime/LuaScript.cpp`, używany szybki interpreter bajtkodu Luau), oraz audio przez
  Web Audio w `miniaudio`.

### 4.4 Eksport „Web” i CI (M): zrobione
- **Stan: zrobione.** `GameExporter` (`application/common/GameExporter.cpp`) obsługuje cel
  `web-wasm`: pakuje `Game/` (zasoby, skrypty Luau i grafy wizualne bez `Saved/`), kopiuje runtime
  `lumora-player.js` / `lumora-player.wasm` z `platforms/web-wasm/`, generuje stronę `index.html`
  z pełnoekranowym płótnem WebGPU i detekcją `navigator.gpu` oraz skrypt lokalnego serwera `serve.py`
  z nagłówkami COOP/COEP. Testy w `tests/WebExportTests.cpp`.

---

## Faza 5: jakość i ulepszenia przekrojowe — zrobione

- **Profiler Tracy (`engine/core/Profiler.{hpp,cpp}`):** opcja CMake `LUMORA_ENABLE_TRACY=ON`
  (pobieranie Tracy 0.11.1 + `TRACY_ENABLE`), makra `LUMORA_PROFILE_FRAME`, `LUMORA_PROFILE_ZONE*`,
  `LUMORA_PROFILE_PLOT`, `LUMORA_PROFILE_THREAD` wpięte w `Renderer`, `Simulation` i `JobSystem`,
  wraz z lekkim wbudowanym buforem `CpuProfiler` działającym także bez Tracy (`tests/ProfilerTests.cpp`).
- **Wyszukiwanie zasobów (`engine/assets/AssetSearch.{hpp,cpp}`, `ContentBrowserPanel`):**
  rekurencyjny indeks projektu (z pominięciem `Saved/` i ukrytych plików), wyszukiwanie rozmyte
  (fuzzy + tokeny) i filtrowanie po typie zasobu bezpośrednio na pasku Content Browsera
  (`tests/AssetSearchTests.cpp`).
- **Zagnieżdżone prefaby (`engine/scene/Prefab.{hpp,cpp}`, `PrefabInstanceComponent`):**
  format `.lprefab` v2 z referencjami `prefabRef`, per-instancyjnymi nadpisaniami (`overrides`),
  rekurencyjnym rozwiązywaniem przez `PrefabResolver`, detekcją cykli i rozpakowywaniem
  `unpackPrefabInstance` (`tests/PrefabTests.cpp`).
- **Wieloscenowość (`engine/scene/MultiScene.{hpp,cpp}`, `Simulation`):** addytywne ładowanie
  podscen (`loadAdditive` z automatycznym mapowaniem kolidujących UUID), czyste wyładowywanie
  (`unloadSubScene`) i zapis pojedynczej podsceny bez mieszania encji (`saveSubScene`,
  `tests/MultiSceneTests.cpp`).
- **Testy wizualne (`engine/renderer/ImageDiff.{hpp,cpp}`, `tests/VisualRegressionTests.cpp`):**
  metryki porównywania obrazów RGBA8 (MSE, PSNR, SSIM, procent zmienionych pikseli), generator
  mapy różnic (`makeDiffHeatmapRgba8`) oraz deterministyczne testy regresji GPU.
- **Dokumentacja:** `docs/ROADMAP.md`, `docs/SCRIPTING.md` i `README.md` zaktualizowane.

---

## Rozbudowa AAA: 7 zrealizowanych podsystemów

1. **Rdzeń i wielowątkowość (`lumora_core`) — zrobione:**
   - Alokatory `LinearAllocator` / `FrameScope`, `PoolAllocator` / `TypedPool<T>`, `TlsfAllocator`
     (`engine/core/MemoryAllocators.{hpp,cpp}`).
   - Sklep ECS w układzie SoA wyrównanym do 64 B z jądrami wsadowymi `BatchKernels`
     (`engine/core/ArchetypeStore.{hpp,cpp}`).
   - Kolejki bezblokadowe `SpscRingBuffer` / `MpmcBoundedQueue` i system zadań na włóknach
     `FiberJobSystem` z `JobCounter` (`engine/core/LockFreeQueue.hpp`, `FiberJobSystem.{hpp,cpp}`).
2. **Potok renderowania AAA (`lumora_renderer`, `lumora_assets`, `shaders/`) — zrobione (pełna integracja w `SceneRenderer` + przełączniki `View > Rendering` w edytorze i odczyt w `ProfilerPanel`):**
   - Dwufazowy culling okluzyjny Hi-Z na GPU i rysowanie pośrednie `drawIndexedIndirect` z czasową
     reprojekcją w `DepthPrepass`, `DepthPrepassPhase2` i `Opaque`
     (`engine/renderer/GpuCulling.{hpp,cpp}`, `shaders/hiz_build.hlsl`, `shaders/gpu_cull.hlsl`).
   - Podział siatek na meshlety 64v/124t i culling stożków normalnych (`engine/assets/Meshlets.{hpp,cpp}`).
   - Globalne oświetlenie ray-traced na polach odległości SDF i cache surfli budowanych z
     rzeczywistych granic siatek i materiałów `.lmat`, zasilające składową ambient diffuse w `Opaque`
     (`engine/renderer/SdfGi.{hpp,cpp}`, `shaders/rtgi_sdf.hlsl`, `shaders/lighting.hlsli`, `shaders/mesh.hlsl`).
   - ReSTIR DI z G-bufferem albedo/metallic (`shaders/mesh_restir.hlsl`), czasowo-przestrzennym
     próbkowaniem rezerwuarów GGX+Burley PBR i cieniami lokalnymi (`engine/renderer/RestirLighting.{hpp,cpp}`,
     `shaders/restir_di.hlsl`, `shaders/restir_spatial.hlsl`) oraz kompozycją HDR z mgłą
     (`shaders/restir_composite.hlsl`).
3. **Fizyka pojazdów, animacja proceduralna i tłum (`lumora_runtime`) — zrobione:**
   - Dynamika pojazdów Pacejka, elipsa tarcia, zawieszenie, skrzynia biegów i LSD
     (`runtime/VehicleDynamics.{hpp,cpp}`, spięte z `PhysicsWorld`).
   - Proceduralne IK (`runtime/ProceduralIk.{hpp,cpp}`) i aktywny ragdoll PID/równowagi
     (`runtime/ActiveRagdoll.{hpp,cpp}`, spięte z `PhysicsWorld`).
   - Unikanie kolizji tłumu RVO2 / ORCA (`runtime/RvoCrowd.{hpp,cpp}`, spięte z `Simulation`).
4. **Strumieniowanie otwartego świata (`lumora_scene`) — zrobione:**
   - Siatka sektorów `.lsector` z kompresją LZ, ładowaniem asynchronicznym i 3-poziomowym HLOD z histerezą
     (`engine/scene/WorldStreaming.{hpp,cpp}`, opcjonalnie w `Simulation::setWorldStreamer`).
5. **Akustyka przestrzenna w czasie rzeczywistym (`lumora_runtime`) — zrobione:**
   - Solver okluzji/Dopplera/pogłosu z filtrami DSP bez alokacji na wątku audio
     (`runtime/SpatialAcoustics.{hpp,cpp}`, opcjonalnie w `AudioWorld::setAcousticsEnabled`).
6. **Wypiekanie zasobów i przyrostowa baza (`lumora_assets`) — zrobione:**
   - Binarny format `.lmesh` z sumą kontrolną oraz przyrostowa baza `AssetDatabase` (hash FNV-1a)
     (`engine/assets/MeshCooker.{hpp,cpp}`, `engine/assets/AssetDatabase.{hpp,cpp}`).
7. **Sieć AAA o niskim opóźnieniu (`lumora_runtime`) — zrobione:**
   - Przewidywanie po stronie klienta, rekoncyliacja i snapshoty delta (`runtime/net/ClientPrediction.{hpp,cpp}`).
   - Historia póz z cofaniem raycastów (`runtime/net/LagCompensation.{hpp,cpp}`, wpięte w `NetSession`).

---

## Kolejność

1. **Faza 0** (fundamenty): bez niej nic dalej się nie zepnie.
2. **1.1 TAA, 1.2 przezroczystość, 3.1 UI gry**: najwięcej widać i najczęściej potrzeba w grach.
3. **2.1-2.3 import i materiały, 1.7 kompresja**: duże sceny i modele z sieci.
4. **1.3-1.6 odbicia, GI, mgła, VSM na GPU**: jakość obrazu.
5. **3.2-3.7 sieć, debugger, animacja, audio, teren, cząsteczki.**
6. **1.8 D3D12, 2.5 materiały w węzłach.**
7. **Faza 4 web** (po 0.3 i 4.1).

Niezależne tory, które mogą iść równolegle (różne pliki): renderer (faza 0-1), zasoby
(2.1-2.2), UI gry (3.1), sieć (3.2), debugger (3.3).

## Sprawdzanie każdego punktu

- testy jednostkowe w `tests/` (CPU) i `RendererTest` z `Renderer::capture` (GPU, piksele);
- render bez okna (`Lumora --headless --render`) z bliska i z daleka, obejrzany przed commitem;
- `ctest` na Linuxie lokalnie, a w CI na Linuxie i Windowsie (oba wymagane do wydania);
- dokumentacja zaktualizowana w tym samym commicie.
