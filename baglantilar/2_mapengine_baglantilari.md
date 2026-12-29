# 2. Harita Motoru (`Landscape/MapEngine`) Bağlantıları

Kamera göğe çıktığında sis/görüş mesafesinin genişlemesi, inişte FPS düşmeden blok/model yüklenmesi ve boş anlarda önbellek tutulması için gereken `MapEngine` değişiklikleri:

---

## 1. `SBlockCache.h` & `SBlockCache.cpp`
- `SBlockCache` yapısına iki üye eklenir:
  ```cpp
  bool PrepareOne(BYTE byKind);
  int  nHeld; // HubTravel önbelleği bu bloğu kaç kez tutuyor (sıfırlamada 0 yapılır)
  ```
- `SBlockCache.cpp` (`#include "client/HubTravel.h"`):
  ```cpp
  bool SBlockCache::PrepareOne(BYTE byKind)
  {
      if ( pCell->byPrepared & byKind )
          return false;
      CHubLoad load;
      if ( byKind == SRegionCell::PREPARED_DUNGEONS )
      {
          for ( size_t i = 0; i < pCell->vecDungeons.size(); ++i )
          {
              if ( !pCell->vecDungeons[i]->EnsureResource(wRegionId) )
                  continue;
              pCell->vecDungeons[i]->record.wState = 0xFFFF;
              UpdateObjectBounds(byKind);
              return true;
          }
      }
      else
      {
          const LVector<SIsBig*>::Type& vecObject =
              byKind == SRegionCell::PREPARED_OBJECTS ? pCell->vecObjects : pCell->vecNearObjects;
          for ( size_t i = 0; i < vecObject.size(); ++i )
              if ( vecObject[i]->Load() )
                  return true;
      }
      pCell->byPrepared |= byKind;
      UpdateObjectBounds(byKind);
      return false;
  }
  ```

---

## 2. `SRegionCache.h` & `SRegionCache.cpp`
- `SRegionCache.h`: `bool PrepareOneObject();`
- `SRegionCache.cpp` (`#include "client/HubTravel.h"`):
  ```cpp
  bool SRegionCache::PrepareOneObject()
  {
      if ( bObjectsPrepared )
          return false;
      CHubLoad load;
      for ( LHashMap<DWORD, SIsBig*>::Type::iterator it = mapLargeObjects.begin(); it != mapLargeObjects.end(); ++it )
          if ( it->second->Load() )
              return true;
      bObjectsPrepared = 1;
      return false;
  }
  ```

---

## 3. `SWorld.h` & `SWorld.cpp`
- **`SWorld.h`:**
  ```cpp
  void PrepareAreaAround(WORD wRegionId, const D3DXVECTOR3* pPlace);
  int  GetLayerAt(int nDistance2) const;
  ```
- **Görüş Mesafesi ve Sis (`ComputeViewDistance` / `UpdateWorld` / ortam güncellemesi):**
  - `s_fViewHeight = HubTravel_Height();` değiştiğinde `ComputeViewDistance` yeniden hesaplanır; `s_fViewHeight > 0` iken `*pfView = max(*pfView, s_fViewHeight * 1.6f + 900.0f)` ve `s_fObjectViewDistance = max(s_fObjectViewDistance, s_fViewHeight * 1.6f + 500.0f)` uygulanır.
  - `HubTravel_Height() > 0.0f` iken `HubTravel_Fog(&m_fFogStart, &m_fFogEnd);` çağrılır.
- **Kare Bütçesi ve Blok Önbellek Limiti (`UpdateWorld`):**
  ```cpp
  HubTravel_OpenFrame();
  m_blockCache.m_nMaxRetained = HubTravel_Keep(s_nRetained, m_blockCache.m_listRetired.size());
  ```
- **Önbellek Temizleme (`UnloadWorldCaches` ve `ClearObjectCaches` başı):**
  ```cpp
  HubTravel_DropAll();
  ```
- **Kademeli Model Yükleme (kare içi döngüler):**
  - Arazi katmanı / alpha oluşturma ve `Acquire` etrafında `CHubLoad load;` ölçümü kullanılır; uzak bloklarda `HubTravel_HasTime()` false dönünce sonraki kareye bırakılır.
- **`SWorld::PrepareAreaAround(WORD wRegionId, const D3DXVECTOR3* pPlace)`:**
  Bölge ortasını değil doğrudan oyuncunun doğacağı koordinatın etrafındaki 15 blok yarıçapı (önce zemin, sonra 700 ms bütçe içinde en yakın 8 blok modeli) öncelikli yükler; geri kalanı `HubTravel_HasTime()` ile iniş sırasındaki karelere yayılır.
- **`SWorld::GetLayerAt(int nDistance2) const`:**
  ```cpp
  int SWorld::GetLayerAt(int nDistance2) const
  {
      if ( !m_adwOption[OPTION_MODEL_LOD] || nDistance2 <= 16 )
          return 0;
      return nDistance2 > 81 ? 3 : nDistance2 > 39 ? 2 : 1;
  }
  ```
- **Tutulan Blok Kaydırma (`SetCurrentRegion`):**
  `if ( it->second.nRefCount <= pBlock->nHeld ) continue;` ile yalnızca `HubTravel` tarafından arka planda tutulan uzak blokların gereksiz yere yeniden konumlandırılması önlenir.
