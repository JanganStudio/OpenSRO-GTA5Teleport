# 1. İstemci (`SilkroadOnline/Client/client`) Bağlantıları

`HubTravel.h` ve `HubTravel.cpp` dosyalarını `SilkroadOnline/Client/client/` altına ekleyip derleme listesine (`CMakeLists.txt` / `build.ninja`) dahil ettikten sonra aşağıdaki hook noktalarını bağlayın.

---

## 1. `CNetProcessIn.h` & `CNetProcessIn.cpp`
Sunucu `0x34B5` (`OnResetClientRequest`) gönderdiğinde istemciyi hemen sıfırlamak yerine önce kamerayı göğe çıkarır; kamera tepeye ulaştığında `CGame::PumpClientMessages` `LeaveRegion` çağırır.

**`CNetProcessIn.h`:**
```cpp
void OnResetClient(CMsgStreamBuffer* pMsg);
void LeaveRegion(WORD wRegionId); // eklendi
void OnResetClientRequest(CMsgStreamBuffer* pMsg);
```

**`CNetProcessIn.cpp`:**
```cpp
#include "HubTravel.h"

void CNetProcessIn::OnResetClient(CMsgStreamBuffer* pMsg)
{
    WORD wRegionId = 0;
    *pMsg >> wRegionId;
    LeaveRegion(wRegionId);
}

void CNetProcessIn::LeaveRegion(WORD wRegionId)
{
    CGWnd::SetDragWindow(NULL);
    BSDebugOutput("OnResetClient : %d", wRegionId);
    g_pCGInterface->CloseInteractionWindows();
    g_pCGInterface->CloseInterfaceWindows();
    g_pGameProcess->ShowRegionLoadingScreen(wRegionId);
    ClearObjectLists();
    m_pChunkStream->ResetCursors();
    BSDebugOutput("OnResetClient - End");
}

void CNetProcessIn::OnResetClientRequest(CMsgStreamBuffer* pMsg)
{
    if ( BeginNetRequest(MSG_RESET_CLIENT_ACK, FALSE) )
    {
        CMsgStreamBuffer msgAck(MSG_RESET_CLIENT_ACK);
        msgAck.BeginWrite();
        msgAck.BeginRead();
        SendNetMessage(&msgAck);
    }
    WORD wRegionId = 0;
    *pMsg >> wRegionId;
    if ( !HubTravel_Start(wRegionId) )
        LeaveRegion(wRegionId);
}
```

---

## 2. `CGame.cpp` (`PumpClientMessages`)
Kamera tepeye çıkana kadar yeni bölgenin ağ paketlerini kuyrukta bekletir, tepeye çıkınca `LeaveRegion` başlatır:
```cpp
#include "HubTravel.h"

// m_clientMsg.PollNetworkStreams(); sonrası:
WORD wRegionId;
if ( m_bPumpMessages && g_pGameProcess && HubTravel_IsUp(&wRegionId) )
    g_pGameProcess->m_pNetProcessIn->LeaveRegion(wRegionId);
while ( m_bPumpMessages && !HubTravel_IsWaiting() )
{
    CMsgStreamBuffer* pMsg = m_clientMsg.PopFrontStream();
    ...
}
```

---

## 3. `CGFXMainFrame.cpp` (Kamera, Kare Yakalama, Bulut/Geçiş Çizimi ve Girdi)
```cpp
#include "HubTravel.h"

// Ana döngü (ProcessFrame başı):
HubTravel_Tick();

// 3B çizim geçişi (GFXMSG_RENDER_3D çevresi):
const SGFXCamera camera = m_Camera;
const bool bSky = HubTravel_Camera(&m_Camera);
SendGraphicsMessage(GFXMSG_RENDER_3D, 0, 0);
m_pProcess->DispatchEnabledPhases();
if ( bSky )
    m_Camera = camera;

// 3B sonrası, 2B öncesi kare yakalama & hız bulanıklığı:
HubTravel_Grab();

// 2B arayüz gizleme (uçuş sırasında pencere çizilmez):
if ( !HubTravel_HidesInterface() )
{
    m_pProcess->OnPhaseMiddle();
    for ( ... )
        (*it)->CGWnd::DispatchEnabledPhasesAlias();
}

// Son görüntü + 3 katmanlı bulut + bölge adı çizimi:
HubTravel_Draw();

// Girdi döngüsü (ProcessInputEvents — tıklama/tuş ile 4x hızlandırma):
if ( HubTravel_OnInput(&msg) )
    continue;

// Yükleme sırasında kare güncelleme sıklığı (RequestFrameUpdate):
if ( dwNow - s_dwLastFrameUpdateTick > (HubTravel_IsSoft() ? 33u : 50u) || bForce )
```

---

## 4. `CGWorld.cpp`
Dünya güncellemesinde (`UpdateWorld`) kameranın gökyüzü konumunu kullanır:
```cpp
#include "HubTravel.h"

SGFXCamera camera = g_pMainFrame->m_Camera;
HubTravel_Camera(&camera);
g_World.UpdateWorld(&camera);
```

---

## 5. `CPSMission.cpp`
```cpp
#include "HubTravel.h"

// OnDestroy / çıkış:
HubTravel_Stop();

// ShowRegionLoadingScreen(WORD wRegionId) başı:
HubTravel_Leave(wRegionId);

// Yükleme bittiğinde (m_bLoadReady == true):
HubTravel_Ready();

// Oyun içi güncelleme döngüsü:
HubTravel_Idle();
```

---

## 6. `CICPlayer.cpp` & `CICharactor.cpp`
**`CICPlayer.cpp` (oyuncu yeni bölgeye doğduğunda):**
```cpp
#include "HubTravel.h"

HubTravel_Arrived(m_wSpawnRegionId, m_vSpawnPos.x, m_vSpawnPos.z);
if ( HubLook_Get(LOOK_TRAVEL) != TRAVEL_PICTURE && !(m_wSpawnRegionId & 0x8000) )
    g_World.PrepareAreaAround(m_wSpawnRegionId, &m_vSpawnPos);
```

**`CICharactor.cpp` (`DrawNameLabels` — uçuş sırasında isim/bar gizleme):**
```cpp
#include "HubTravel.h"

if ( g_World.IsOptionEnabled(kWorldOptionHideLabels) || HubTravel_IsFlying() )
    return;
```

---

## 7. Cihaz Sıfırlama (`OnLostDevice`) & Ses Kaynağı
- Direct3D cihaz sıfırlanmadan önce (`OnLostDevice` / `HubHd.cpp`) **`HubTravel_Release();`** çağrılır.
- `HubSlot.rc` içine rüzgâr sesi kaynağı eklenir:
  ```rc
  SES_RUZGAR       RCDATA "slot\\ses_ruzgar.wav"
  ```
- Ayarlar penceresi (`CIFHubPicture.cpp` / `HubHd.h`) içinde `LOOK_TRAVEL` (`Resimli`, `Yumuşak geçiş`, `Gökten iniş`) ve `LOOK_KEEP` (`Kapalı`, `Az`, `Orta`, `Çok`) seçenekleri tanımlanır.
