# Delight

Masaüstünü **DXGI Desktop Duplication** ile GPU üzerinde sıfır kopyalamayla yakalayıp, imlecin etrafındaki dokudan gerçek zamanlı **yükseklik haritası (heightmap) → normal map → 3B nokta ışık** hesaplayan şeffaf ve tıklama geçiren Windows overlay prototipi.

## Mimari

- **Direct3D 11 + DXGI Desktop Duplication (`IDXGIOutputDuplication`)**: Ekran tamponunu CPU'ya kopyalamadan GPU'da tutar; masaüstü sabitken son kareyi yeniden kullanır.
- **DirectComposition (`DXGI_ALPHA_MODE_PREMULTIPLIED`)**: Ekran boyutunda şeffaf, en üstte (`WS_EX_TOPMOST`) ve tıklama geçiren (`WS_EX_TRANSPARENT` + `WM_NCHITTEST -> HTNOWHERE`) bir host pencereye yalnızca imleç etrafındaki `2R × 2R` alanı çizer.
- **Kendi kendini yakalamayı engelleme**: `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)` sayesinde overlay gözle görünür ama ekran yakalamaya girmez (geri besleme döngüsü oluşmaz).
- **HLSL Shader (`shaders/delight.hlsl`)**: Çok ölçekli Scharr filtresiyle yüzey normali çıkarır, imlecin üzerinde sanal bir 3B ışık (diffuse + Blinn-Phong specular + yumuşak radial geçiş) uygular.

## Derleme

Visual Studio 2022 + CMake ile:

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

## Çalıştırma

```powershell
.\build\Release\Delight.exe
```

Sistem tepsisindeki simgeye sağ tıklayarak veya aşağıdaki kısayollarla kontrol edebilirsiniz.

### Otomatik Doğrulama (`--self-test`)

```powershell
.\build\Release\Delight.exe --self-test
```

## Kısayollar

| Kısayol | İşlev |
| --- | --- |
| `Ctrl + Alt + P` | Duraklat / Devam et |
| `Ctrl + Alt + M` | Işık modunu değiştir (Doğal Satin / Stüdyo Işık / Fırçalanmış Metal) |
| `Ctrl + Alt + S` | Gölgeleri aç / kapat |
| `Ctrl + Alt + I` | Heightmap yüksekliğini ters çevir |
| `Ctrl + Alt + R` | `shaders/delight.hlsl` dosyasını canlı yeniden yükle |
| `Ctrl + Alt + ↑ / ↓` | Işık yarıçapını artır / azalt (`100–600 px`) |
| `Ctrl + Alt + → / ←` | Kabartma şiddetini (`normalStrength`) artır / azalt (`0.5–8.0`) |
| `Ctrl + Alt + PageUp / PageDown` | Gölge yoğunluğunu artır / azalt (`0.1–1.0`) |
| `Ctrl + Alt + Home / End` | Işık Z yüksekliğini artır / azalt (`60–500 px`) |
| `Ctrl + Alt + Q` | Çıkış |
