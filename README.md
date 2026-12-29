# OpenSRO — GTA 5 Tarzı Yükleme Ekransız Işınlanma (`HubTravel`)

Bu depo, OpenVSRO 64-bit istemcisindeki **yalnızca GTA 5 tarzı yükleme ekransız ışınlanma (Gökten İniş / Yumuşak Geçiş)** modülünü ve istemci/harita motoru bağlantı noktalarını içerir.

## Nasıl Çalışır?

Üç geçiş modu destekler (`HubTravel.h`):
- **`TRAVEL_SKY` (Gökten İniş — GTA 5 Kamerası):**
  1. Sunucu bölge sıfırlama (`0x34B5` / `OnResetClientRequest`) istediğinde `HubTravel_Start(wRegion)` devreye girer; kamera 3 sıçrayışla (`270 → 820 → 2250` birim) karakterden gökyüzüne çıkar, hız bulanıklığı (*radial zoom blur*) ve rüzgâr sesi (`ses_ruzgar.wav`) çalar.
  2. Kamera en tepedeyken son görüntü yakalanır (`s_pOld`), üstüne prosedürel 3 katmanlı kayan bulutlar ve yeni bölgenin adı + ince yükleme çizgisi çizilirken arka planda yeni bölge paketleri ve arazisi yüklenir.
  3. Yeni bölge hazır olunca (`HubTravel_Ready`) kamera aynı 3 kademede yeni konuma inip oyuncunun normal kamerasına pürüzsüzce bağlanır.
  4. Tuşa basma veya tıklama uçuş hızını **4×** hızlandırır; yükleme 7 saniyeyi aşarsa güvenli yedek olarak klasik yükleme ekranına geçer.
- **`TRAVEL_SOFT` (Yumuşak Geçiş):** Zindan / kapalı alanlarda (gökyüzü olmadığından) otomatik olarak devreye girer; eski bölgenin son karesi hafif bulanıklaşıp karararak yeni bölgeye yumuşak erir.
- **`TRAVEL_PICTURE` (Klasik):** Oyunun orijinal yükleme ekranı.

### Akıcı Geçiş İçin Harita Yükleme Optimizasyonları
- **Kare Bütçeli Yükleme (`CHubLoad`, `HubTravel_OpenFrame`, `HubTravel_HasTime`):** Yeni bölgeye indikten sonra yakındaki modeller hemen, uzaktakiler FPS düşürmeden sonraki karelere yayılarak yüklenir.
- **Akıllı Önbellek (`HubTravel_Keep`, `HubTravel_Idle`, `HubTravel_Arrived`):** Boş anlarda (boş RAM yeterliyse) şehirler ve en çok gidilen 12 nokta arka planda hazır tutulur; bir sonraki ışınlanma neredeyse anlık olur.

---

## Depo İçeriği

| Dosya | Açıklama |
|---|---|
| `SilkroadOnline/Client/client/HubTravel.h` | Genel API ve `CHubLoad` zamanlayıcısı |
| `SilkroadOnline/Client/client/HubTravel.cpp` | Kamera, 3 katmanlı bulut, radial blur, durum makinesi ve blok önbellek motoru |
| `SilkroadOnline/Client/client/slot/ses_ruzgar.wav` | Kamera sıçrayışlarındaki rüzgâr (`SES_RUZGAR`) efekti |
| `baglantilar/1_client_baglantilari.md` | İstemci dosyalarındaki (`CGame`, `CGFXMainFrame`, `CNetProcessIn`, `CPSMission` vb.) tüm hook noktaları |
| `baglantilar/2_mapengine_baglantilari.md` | `Landscape/MapEngine` (`SWorld`, `SBlockCache`, `SRegionCache`) bağlantı ve ek fonksiyonları |

---

## Dış Yardımcı Bağımlılıkları (Başka Projeye Aktarırken)

`HubTravel.cpp` içinde OpenSRO'nun diğer modüllerinden kullanılan yalnızca birkaç küçük yardımcı çağrı vardır; başka bir OpenVSRO istemcisine aktarırken istersen bunları 1 satırla kendi karşılığına bağlayabilir veya sabitleyebilirsin:

- `HubLook_Get(LOOK_TRAVEL)` → `TRAVEL_SKY` / `TRAVEL_SOFT` / `TRAVEL_PICTURE` ayarı (varsayılan `TRAVEL_SKY` dönebilir)
- `HubLook_Get(LOOK_KEEP)` → Bellekte tutulacak bölge seviyesi `0..3`
- `HubLook_InWorld()` → Oyuncu harita içindeyken `true`
- `HubArena_IsOn()` → Özel arena/turnuva modunda kapatmak için (`false` dönebilir)
- `HubSpeed_IsFast()` → Düşük grafik/hız modunda radial blur'u kapatmak için (`false` dönebilir)
- `HubFlat_Pause / HubFlat_Flush` → 2B toplu çizim yığını kullanıyorsan çağır, yoksa boş bırakılabilir
- `HubPaint_*` & `HubSkin_*` → Yalnızca `DrawWords()` içinde bölge adı ve alt yükleme çizgisini çizmek için kullanılır
- `SlotSound_Open / SlotSound_Play("SES_RUZGAR", ...)` → `ses_ruzgar.wav` rüzgâr sesini çalar (`Whoosh()`)
