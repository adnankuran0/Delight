# Delight

Masaüstünü **DXGI Desktop Duplication** ile GPU üzerinde sıfır kopyalamayla yakalayıp, imlecin etrafındaki dokudan gerçek zamanlı **yükseklik haritası (heightmap) → normal map → 3B nokta ışık** hesaplayan şeffaf ve tıklama geçiren Windows overlay prototipi.

## Çoklu monitör

Genişletilmiş masaüstünde ışık imlecin bulunduğu ekrana otomatik geçer. Her ekran için bağlı olduğu ekran kartında ayrı bir DXGI yakalama oturumu ve şeffaf pencere hazırlanır. Yalnızca etkin ekranda çizim yapılır. Tepsi ayarları ve kısayollar tüm ekranlarda ortaktır. Windows ekran düzeni değiştiğinde ekranlar yeniden algılanır.

## Mimari

- **Direct3D 11 + DXGI Desktop Duplication (`IDXGIOutputDuplication`)**: Ekran tamponunu CPU'ya kopyalamadan GPU'da tutar; masaüstü sabitken son kareyi yeniden kullanır.
- **DirectComposition (`DXGI_ALPHA_MODE_PREMULTIPLIED`)**: Ekran boyutunda şeffaf, en üstte (`WS_EX_TOPMOST`) ve tıklama geçiren (`WS_EX_TRANSPARENT` + `WM_NCHITTEST -> HTNOWHERE`) bir host pencereye yalnızca imleç etrafındaki `2R × 2R` alanı çizer.
- **Kendi kendini yakalamayı engelleme**: `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)` sayesinde overlay gözle görünür ama ekran yakalamaya girmez (geri besleme döngüsü oluşmaz).
- **HLSL Shader (`shaders/delight.hlsl`)**: Çok ölçekli Scharr filtresiyle yüzey normali çıkarır, imlecin üzerinde sanal bir 3B ışık (diffuse + Blinn-Phong specular + yumuşak radial geçiş) uygular.

- **GPU dalga simülasyonu** her tıklama için 320 × 320 piksellik alanı 128 × 128 hücrede işler. Her tıklamada engel haritası bir kez hazırlanır. İnce yazı çizgilerinin etkisi yalnızca bu haritada filtrelenir. Yansıma sınırları 0,63–0,77 geçiş aralığı veya belirgin yerel yükseklik farkı kullanılarak her hücrede ofsetsiz belirlenir. Üç bağımsız alan 70 Hz sabit zaman adımıyla güncellenir. Etkin dalga yokken simülasyon çizim çağrısı yapılmaz.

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

Her ekranın konumunu ve çözünürlüğünü raporlar. Yakalama, çizim ve ekranlar arası pencere geçişini sınar.

```powershell
.\build\Release\Delight.exe --self-test
```

Sistem tepsisi menüsündeki **Hız ve ivme tepkisi** varsayılan olarak açıktır. Işık imleci hafifçe geriden takip eder. Hız arttıkça yarıçap en fazla %45 küçülür ve imleç durduğunda eski boyutuna döner.

### Ses modu

Sistem tepsisindeki **Ses modu (Müzik görselleştirici)** seçeneğiyle açılıp kapatılır. Varsayılan olarak açıktır. Bas seviyesini sürekli izler. Güçlü vuruşlarda ışık hızlıca kısılır, bas uzun süre devam ettiğinde normal parlaklığına yaklaşır. Sürekli basın üzerine gelen vuruşlara tepki vermeye devam eder. Doğrudan ışık şiddeti en fazla %82 azalır.

Ses modu WASAPI Loopback ile varsayılan ses çıkışını dinler. Mikrofonu kullanmaz, ses kaydetmez ve yarıçapı değiştirmez. Hız ve ivme tepkisi bağımsız çalışır. `--audio-test` sentetik sinyallerle ses tepkisini ve WASAPI bağlantısını sınar.

## Kısayollar

| Kısayol | İşlev |
| --- | --- |
| `Ctrl + Alt + P` | Duraklat / Devam et |
| `Ctrl + Alt + M` | Fırçalanmış Metal, Doğal Satin ve Stüdyo Işık arasında geçiş yapar. Yalnızca ışık şiddeti ve rengi değişir. |
| `Ctrl + Alt + S` | Gölgeleri aç / kapat |
| `Ctrl + Alt + C` | Otomatik ışık rengini aç / kapat. Varsayılan olarak açık. İmleç çevresindeki baskın renge yumuşakça uyum sağlar, nötr alanlarda seçili modun rengine döner. |
| `Ctrl + Alt + F` | Tıklama dalgasını aç / kapat (varsayılan olarak açık). Sol tıklamada dalga 1,2 saniye sürer. Sağ tıklamada daha küçük ve hafif bir dalga 0,72 saniyede sönümlenir. Son üç tıklamanın dalgaları aynı anda görünebilir. |
| `Ctrl + Alt + I` | Heightmap yüksekliğini ters çevir |
| `Ctrl + Alt + R` | `shaders/delight.hlsl` dosyasını canlı yeniden yükle |
| `Ctrl + Alt + ↑ / ↓` | Işık yarıçapını artır / azalt (`100–600 px`) |
| `Ctrl + Alt + → / ←` | Kabartma şiddetini (`normalStrength`) artır / azalt (`0.5–8.0`) |
| `Ctrl + Alt + PageUp / PageDown` | Gölge yoğunluğunu artır / azalt (`0.1–1.0`) |
| `Ctrl + Alt + Home / End` | Işık Z yüksekliğini artır / azalt (`60–500 px`) |
| `Ctrl + Alt + Q` | Çıkış |
