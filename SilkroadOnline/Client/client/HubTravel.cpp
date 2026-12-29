#include "NavMesh_new/RegionManagerBody.h"      // winsock2.h before windows.h
#include "HubTravel.h"
#include "HubArena.h"
#include "HubFlat.h"
#include "HubHd.h"
#include "HubPaint.h"
#include "HubSkin.h"
#include "HubSlotSound.h"
#include "HubSpeed.h"
#include "CControler.h"
#include "CGEffSoundBody.h"
#include "CGFXMainFrame.h"
#include "CGFXVideo3d.h"
#include "CGWnd.h"
#include "CICPlayer.h"
#include "CPSMission.h"
#include "CRStateMgr.h"
#include "CTextStringManager.h"
#include "SGFXCamera.h"
#include "Landscape/MapEngine/SWorld.h"
#include "Landscape/MapEngine/SBlockCache.h"
#include "Landscape/MapEngine/SRegionCache.h"
#include "Landscape/MapEngine/SRegionCell.h"
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

extern WORD g_wOriginRegionId;                  // the region the player's coordinates start in

namespace
{
    float Clamp01(float f)                              { return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f; }
    float Smooth(float f)                               { f = Clamp01(f); return f * f * (3.0f - 2.0f * f); }
    float Between(float fFrom, float fTo, float f)      { return Smooth((f - fFrom) / (fTo - fFrom)); }
    float Lerp(float a, float b, float f)               { return a + (b - a) * f; }

    double NowMs()
    {
        static double s_dPerMs = 0.0;
        LARGE_INTEGER n;
        if ( s_dPerMs == 0.0 )
        {
            QueryPerformanceFrequency(&n);
            s_dPerMs = n.QuadPart / 1000.0;
        }
        QueryPerformanceCounter(&n);
        return n.QuadPart / s_dPerMs;
    }

    // How much memory of the computer is free, in MB; asked once in a while.
    DWORD FreeMemory()
    {
        static DWORD s_dwNext = 0, s_nFree = 0;
        const DWORD dwNow = GetTickCount();
        if ( !s_dwNext || (int)(dwNow - s_dwNext) >= 0 )
        {
            s_dwNext = (dwNow + 1500) | 1;
            MEMORYSTATUSEX status = { sizeof(status) };
            s_nFree = GlobalMemoryStatusEx(&status) ? (DWORD)(status.ullAvailPhys >> 20) : 4096;
        }
        return s_nFree;
    }

    // ---- the state ------------------------------------------------------------------------------------------

    enum EState
    {
        WAY_NONE,
        WAY_RISING,             // the camera goes up
        WAY_TOP,                // it is up: the world may go as soon as the picture of it is taken
        WAY_LOADING,            // the last picture stays
        WAY_ARRIVING,           // the new place is drawn behind it, until that goes smoothly
        WAY_FALLING,            // the camera comes down
        WAY_FADING              // no sky: the last picture goes
    };
    EState  s_nState = WAY_NONE;
    bool    s_bSky = false;                     // this way goes through the sky
    bool    s_bTold = false;                    // IsUp has answered
    bool    s_bFromTop = false;                 // the picture was taken from the sky, else from the ground
    bool    s_bPlain = false;                   // .. or it is the game's own loading picture
    WORD    s_wRegion = 0;                      // where to
    float   s_fTime = 0.0f, s_fSince = 0.0f;    // ms in this state: as the camera sees it, by the clock
    float   s_fRate = 1.0f;                     // a key makes the camera faster
    int     s_nLeg = -1, s_nGood = 0;
    float   s_fHeight = 0.0f, s_fFov = 60.0f, s_fYaw = 0.0f;    // of the camera in the sky
    float   s_fSpeed = 0.0f;                    // how fast it leaves (or comes, below 0): the logarithm of the distance, per second
    float   s_fWayX = 0.0f, s_fWayZ = 0.0f;     // the direction to the new place, 0 when nobody knows
    float   s_fPan = 0.0f, s_fPanSpeed = 0.0f;  // how far the sky has gone along it
    float   s_fCover = 0.0f;                    // 1: the clouds hide the loading
    float   s_fSkyYaw = 0.0f;                   // the clouds turn after the camera
    float   s_fTopHeight = 0.0f, s_fTopFov = 60.0f, s_fTopYaw = 0.0f;       // of the camera that saw the last picture
    float   s_fProgress = 0.0f;
    DWORD   s_dwArrived = 0;                    // GetTickCount
    float   s_afTint[3] = { 1.0f, 1.0f, 1.0f }; // the light on the clouds
    std::wstring s_strPlace;                    // its name

    const float PATIENCE = 7000.0f;             // ms; then the game's own loading picture comes
    const float GIVES_WAY = 500.0f;
    const float FADES = 650.0f;
    const float PAN_SPEED = 1100.0f, PAN_REST = 280.0f, PAN_REST_TIME = 760.0f;     // units per second; the end of it is the camera's

    void SetState(EState nState)
    {
        s_nState = nState;
        s_fTime = s_fSince = 0.0f;
        s_nLeg = -1;
        s_nGood = 0;
        if ( nState == WAY_NONE )
        {
            s_fHeight = s_fSpeed = 0.0f;
            s_fRate = 1.0f;
        }
    }

    bool IsAway() { return s_nState == WAY_RISING || s_nState == WAY_TOP || ((s_nState == WAY_ARRIVING || s_nState == WAY_FALLING) && s_bSky); }

    // ---- the camera -----------------------------------------------------------------------------------------

    // A place of the camera over the player. The first one is the game's own.
    struct SPose { float fPitch, fDistance, fFov, fTurn; };
    const SPose s_aPose[4] =
    {
        { 0.0f, 0.0f, 0.0f, 0.0f }, { 1.26f, 270.0f, 60.0f, 0.05f }, { 1.50f, 820.0f, 58.0f, 0.10f }, { 1.5533f, 2250.0f, 55.0f, 0.15f },
    };
    const float DRIFT = 1.035f;                 // where it stops it still drifts by that much

    // A jump, a short stop, and so on. The way down is the same from the other end.
    struct SLeg { float fTime; int nFrom, nTo; };
    const SLeg s_aUp[]   = { { 400.0f, 0, 1 }, { 150.0f, 1, 1 }, { 270.0f, 1, 2 }, { 150.0f, 2, 2 }, { 300.0f, 2, 3 }, { 110.0f, 3, 3 } };
    const SLeg s_aDown[] = { { 380.0f, 3, 3 }, { 300.0f, 3, 2 }, { 140.0f, 2, 2 }, { 270.0f, 2, 1 }, { 140.0f, 1, 1 }, { 480.0f, 1, 0 } };
    enum { LEGS = _countof(s_aUp) };
    C_ASSERT(_countof(s_aDown) == _countof(s_aUp));

    float LengthOf(const SLeg* pLeg)
    {
        float f = 0.0f;
        for ( int i = 0; i < LEGS; ++i )
            f += pLeg[i].fTime;
        return f;
    }

    // *pfTime: what is left of it in the leg.
    int LegAt(const SLeg* pLeg, float* pfTime)
    {
        int i = 0;
        for ( ; i < LEGS - 1 && *pfTime >= pLeg[i].fTime; ++i )
            *pfTime -= pLeg[i].fTime;
        return i;
    }

    SPose PoseAt(bool bUp, float fTime, const SPose& own, float* pfSpeed)
    {
        const SLeg* const pLeg = bUp ? s_aUp : s_aDown;
        const SLeg& leg = pLeg[LegAt(pLeg, &fTime)];
        const float f = Clamp01(fTime / leg.fTime);
        SPose a = leg.nFrom ? s_aPose[leg.nFrom] : own, b = leg.nTo ? s_aPose[leg.nTo] : own;
        float fPart = f, fSlope = 1.0f;
        if ( leg.nFrom == leg.nTo )
        {
            (bUp ? b : a).fDistance *= DRIFT;
        }
        else
        {
            if ( bUp && leg.nFrom )
                a.fDistance *= DRIFT;
            if ( !bUp && leg.nTo )
                b.fDistance *= DRIFT;
            fPart = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
            fSlope = 30.0f * f * f * (1.0f - f) * (1.0f - f);
        }
        const float fGrows = logf(b.fDistance / a.fDistance);
        *pfSpeed = fGrows * fSlope * 1000.0f / leg.fTime;
        const SPose pose = { Lerp(a.fPitch, b.fPitch, fPart), a.fDistance * expf(fGrows * fPart), Lerp(a.fFov, b.fFov, fPart), Lerp(a.fTurn, b.fTurn, fPart) };
        return pose;
    }

    // What is left of the way through the sky when the camera is over the new place: 1 at the start of the way down.
    float PanLeft()
    {
        if ( s_nState != WAY_FALLING )
            return 1.0f;
        const float f = 1.0f - Clamp01(s_fTime / PAN_REST_TIME);
        return f * f * f;
    }

    // 1: the windows of the game are there, 0: they are not drawn.
    float WindowsPart()
    {
        switch ( s_nState )
        {
        case WAY_RISING:    return 1.0f - Clamp01(s_fTime / 170.0f);
        case WAY_FALLING:   return Clamp01((s_fTime - (LengthOf(s_aDown) - 280.0f)) / 280.0f);
        case WAY_LOADING:   return s_fSince > PATIENCE ? 1.0f : 0.0f;
        case WAY_TOP:
        case WAY_ARRIVING:  return 0.0f;
        default:            return 1.0f;
        }
    }

    // How much of the last picture still lies over everything.
    float PictureAlpha()
    {
        switch ( s_nState )
        {
        case WAY_LOADING:   return 1.0f - Between(PATIENCE, PATIENCE + GIVES_WAY, s_fSince);
        case WAY_ARRIVING:  return 1.0f;
        case WAY_FALLING:   return 1.0f - Between(0.0f, 430.0f, s_fTime);
        case WAY_FADING:    return 1.0f - Between(0.0f, FADES, s_fTime);
        default:            return 0.0f;
        }
    }

    void Whoosh(float fVolume, float fRate)
    {
        if ( !g_pSoundBody || g_pSoundBody->m_lMasterVolume <= -10000 )       // the player turned it off
            return;
        if ( !SlotSound_IsOpen() )
        {
            SlotSound_Open();
            SlotSound_SetVolumes(0.7f, 0.0f);
        }
        SlotSound_Play("SES_RUZGAR", fVolume * powf(10.0f, g_pSoundBody->m_lMasterVolume / 2000.0f), fRate);
    }

    // The direction to a region on the map.
    void SetWay(WORD wRegion)
    {
        s_fWayX = s_fWayZ = s_fPan = s_fPanSpeed = 0.0f;
        if ( !g_pLocalPlayer || ((wRegion | g_wOriginRegionId) & 0x8000) )
            return;
        const D3DXVECTOR3& vPlayer = g_pLocalPlayer->m_vWorldPos;
        const float x = ((int)LOBYTE(wRegion) - (int)LOBYTE(g_wOriginRegionId)) * 1920.0f + 960.0f - vPlayer.x;
        const float z = ((int)HIBYTE(wRegion) - (int)HIBYTE(g_wOriginRegionId)) * 1920.0f + 960.0f - vPlayer.z;
        const float f = sqrtf(x * x + z * z);
        if ( f < 1500.0f )
            return;
        s_fWayX = x / f;
        s_fWayZ = z / f;
    }

    void SetPlace(WORD wRegion)
    {
        wchar_t sz[16];
        swprintf_s(sz, _countof(sz), L"%d", wRegion);
        const LWString* pName = g_TextStringManager.GetText(sz);
        s_strPlace = pName && !pName->empty() && *pName != sz ? std::wstring(pName->c_str()) : std::wstring();
    }

    // The light of the world on the clouds; fPart: how much of the change is taken over.
    void TakeTint(float fPart)
    {
        const D3DXVECTOR3& vFog = g_World.m_vFogColor;
        const D3DXVECTOR3 vLight = g_World.m_vLightAmbient + g_World.m_vLightDiffuse * 0.7f;
        const float fLight = 0.22f + 0.78f * Clamp01(vLight.x * 0.30f + vLight.y * 0.55f + vLight.z * 0.15f);
        const float afFog[3] = { vFog.x, vFog.y, vFog.z };
        for ( int i = 0; i < 3; ++i )
            s_afTint[i] = Lerp(s_afTint[i], Clamp01(Lerp(afFog[i], 1.0f, 0.62f) * fLight), fPart);
    }

    // ---- the pictures ---------------------------------------------------------------------------------------

    CHubDevice          s_pDevice;                      // the one everything here belongs to
    IDirect3DTexture9*  s_pOld = NULL;                  // the last picture
    IDirect3DTexture9*  s_pScene = NULL;                // this frame without the windows
    IDirect3DTexture9*  s_apQuarter[2] = { NULL };      // the last picture, smaller and soft (the second one)
    IDirect3DTexture9*  s_apTiny[2] = { NULL };         // .. a sixteenth
    IDirect3DTexture9*  s_pCloud = NULL;
    UINT                s_cx = 0, s_cy = 0;             // of the screen
    bool                s_bPicture = false;             // s_pOld has one
    bool                s_bScene = false;               // s_pScene has this frame
    bool                s_bWanted = false;              // the world of the next frame is to be kept as the last picture
    bool                s_bWantAll = false;             // .. all of that frame
    enum { CLOUD_SIDE = 256 };

    template <class T> void Drop(T*& p)
    {
        if ( p )
            p->Release();
        p = NULL;
    }

    float Lattice(int x, int y, int nPeriod, DWORD dwSeed)
    {
        DWORD dw = (DWORD)(x % nPeriod) * 374761393u + (DWORD)(y % nPeriod) * 668265263u + dwSeed * 2246822519u;
        dw = (dw ^ (dw >> 13)) * 1274126177u;
        return ((dw ^ (dw >> 16)) & 0xFFFF) / 65535.0f;
    }

    // Fits together at its edges.
    float CloudNoise(float x, float y, int nPeriod, DWORD dwSeed)
    {
        const int nX = (int)x, nY = (int)y;
        const float fX = Smooth(x - nX), fY = Smooth(y - nY);
        return Lerp(Lerp(Lattice(nX, nY, nPeriod, dwSeed), Lattice(nX + 1, nY, nPeriod, dwSeed), fX),
                    Lerp(Lattice(nX, nY + 1, nPeriod, dwSeed), Lattice(nX + 1, nY + 1, nPeriod, dwSeed), fX), fY);
    }

    bool MakeCloud(IDirect3DDevice9* pDevice)
    {
        if ( FAILED(pDevice->CreateTexture(CLOUD_SIDE, CLOUD_SIDE, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &s_pCloud, NULL)) )
            return false;
        D3DLOCKED_RECT lock;
        if ( FAILED(s_pCloud->LockRect(0, &lock, NULL, 0)) )
        {
            Drop(s_pCloud);
            return false;
        }
        for ( int y = 0; y < CLOUD_SIDE; ++y )
        {
            DWORD* const pRow = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits) + y * lock.Pitch);
            for ( int x = 0; x < CLOUD_SIDE; ++x )
            {
                float fSum = 0.0f, fAll = 0.0f, fPart = 0.5f;
                for ( int nPeriod = 4, i = 0; i < 5; ++i, nPeriod *= 2, fPart *= 0.52f )
                {
                    fSum += CloudNoise((float)x * nPeriod / CLOUD_SIDE, (float)y * nPeriod / CLOUD_SIDE, nPeriod, 11 + i) * fPart;
                    fAll += fPart;
                }
                const float f = fSum / fAll;
                const float fThick = Between(0.44f, 0.74f, f);
                const DWORD dwLight = (DWORD)(255.0f * (0.84f + 0.16f * Between(0.50f, 0.80f, f)));
                pRow[x] = (DWORD)(fThick * 255.0f) << 24 | dwLight << 16 | dwLight << 8 | dwLight;
            }
        }
        s_pCloud->UnlockRect(0);
        return true;
    }

    bool MakeTarget(UINT cx, UINT cy, IDirect3DTexture9** ppOut)
    {
        return *ppOut || SUCCEEDED(s_pDevice->CreateTexture(max(1u, cx), max(1u, cy), 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, ppOut, NULL));
    }

    bool Prepare()
    {
        IDirect3DDevice9* const pDevice = g_RStateMgr.m_pDevice;
        if ( !pDevice )
            return false;
        if ( pDevice != s_pDevice )
        {
            // What the old device had went with it.
            s_pOld = s_pScene = s_apQuarter[0] = s_apQuarter[1] = s_apTiny[0] = s_apTiny[1] = s_pCloud = NULL;
            s_cx = s_cy = 0;
            s_bPicture = s_bScene = false;
            s_pDevice = pDevice;
        }
        if ( !s_cx )
        {
            IDirect3DSurface9* pBack = NULL;
            D3DSURFACE_DESC desc;
            if ( SUCCEEDED(pDevice->GetRenderTarget(0, &pBack)) && SUCCEEDED(pBack->GetDesc(&desc)) )
            {
                s_cx = desc.Width;
                s_cy = desc.Height;
            }
            Drop(pBack);
            if ( !s_cx )
                return false;
        }
        return (s_pCloud || MakeCloud(pDevice)) && MakeTarget(s_cx, s_cy, &s_pOld) && MakeTarget(s_cx, s_cy, &s_pScene)
               && MakeTarget(s_cx / 4, s_cy / 4, &s_apQuarter[0]) && MakeTarget(s_cx / 4, s_cy / 4, &s_apQuarter[1])
               && MakeTarget(s_cx / 16, s_cy / 16, &s_apTiny[0]) && MakeTarget(s_cx / 16, s_cy / 16, &s_apTiny[1]);
    }

    // The states of flat pictures for as long as it lives; then everything is as it was.
    class CSheet
    {
    public:
        CSheet()
        {
            HubFlat_Pause(true);
            g_RStateMgr.FlushRenderStates();
            for ( int i = 0; i < RENDERS; ++i )
            {
                g_RStateMgr.GetRenderState(s_aRender[i].type, &m_adwRender[i]);
                g_RStateMgr.SetRenderState(s_aRender[i].type, s_aRender[i].dwValue);
            }
            for ( int i = 0; i < STAGES; ++i )
            {
                s_pDevice->GetTextureStageState(s_aStage[i].dwStage, s_aStage[i].type, &m_adwStage[i]);
                g_RStateMgr.SetTextureStageState(s_aStage[i].dwStage, s_aStage[i].type, s_aStage[i].dwValue);
            }
            for ( int i = 0; i < SAMPLERS; ++i )
            {
                s_pDevice->GetSamplerState(0, s_aSampler[i].type, &m_adwSampler[i]);
                g_RStateMgr.SetSamplerState(0, s_aSampler[i].type, s_aSampler[i].dwValue);
            }
            g_RStateMgr.SetVertexShader(NULL);
            s_pDevice->SetPixelShader(NULL);
            g_RStateMgr.SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
        }
        ~CSheet()
        {
            g_RStateMgr.SetTexture(0, NULL);
            for ( int i = 0; i < SAMPLERS; ++i )
                g_RStateMgr.SetSamplerState(0, s_aSampler[i].type, m_adwSampler[i]);
            for ( int i = 0; i < STAGES; ++i )
                g_RStateMgr.SetTextureStageState(s_aStage[i].dwStage, s_aStage[i].type, m_adwStage[i]);
            for ( int i = 0; i < RENDERS; ++i )
                g_RStateMgr.SetRenderState(s_aRender[i].type, m_adwRender[i]);
            HubFlat_Pause(false);
        }

        static void Address(DWORD dwAddress)
        {
            g_RStateMgr.SetSamplerState(0, D3DSAMP_ADDRESSU, dwAddress);
            g_RStateMgr.SetSamplerState(0, D3DSAMP_ADDRESSV, dwAddress);
        }
        // Everything of cx x cy; afUV: left top, right top, left bottom, right bottom. bOwnAlpha: the alpha of the picture counts.
        static void Quad(IDirect3DTexture9* pTexture, const float (&afUV)[4][2], DWORD dwColor, bool bOwnAlpha, float cx, float cy)
        {
            const float r = cx - 0.5f, b = cy - 0.5f;
            const struct { float x, y, z, rhw; DWORD dwColor; float u, v; } a[4] =
            {
                { -0.5f, -0.5f, 0.0f, 1.0f, dwColor, afUV[0][0], afUV[0][1] }, { r, -0.5f, 0.0f, 1.0f, dwColor, afUV[1][0], afUV[1][1] },
                { -0.5f, b, 0.0f, 1.0f, dwColor, afUV[2][0], afUV[2][1] }, { r, b, 0.0f, 1.0f, dwColor, afUV[3][0], afUV[3][1] },
            };
            g_RStateMgr.SetTexture(0, pTexture);
            g_RStateMgr.SetTextureStageState(0, D3DTSS_COLOROP, pTexture ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
            g_RStateMgr.SetTextureStageState(0, D3DTSS_ALPHAOP, pTexture && bOwnAlpha ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
            g_RStateMgr.DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, a, sizeof(a[0]));
        }
        // The middle of a picture, fZoom times as large, moved by (fU, fV).
        static void Picture(IDirect3DTexture9* pTexture, float fAlpha, float fZoom = 1.0f, float fU = 0.0f, float fV = 0.0f, float cx = (float)s_cx, float cy = (float)s_cy)
        {
            if ( fAlpha <= 0.0f )
                return;
            const float f = 0.5f / fZoom, u0 = 0.5f - f + fU, u1 = 0.5f + f + fU, v0 = 0.5f - f + fV, v1 = 0.5f + f + fV;
            const float afUV[4][2] = { { u0, v0 }, { u1, v0 }, { u0, v1 }, { u1, v1 } };
            Quad(pTexture, afUV, (DWORD)(Clamp01(fAlpha) * 255.0f + 0.5f) << 24 | 0xFFFFFF, false, cx, cy);
        }
        static void Fill(DWORD dwColor)
        {
            static const float s_afUV[4][2] = { { 0.0f } };
            if ( dwColor >> 24 )
                Quad(NULL, s_afUV, dwColor, false, (float)s_cx, (float)s_cy);
        }

    private:
        enum { RENDERS = 9, STAGES = 8, SAMPLERS = 5 };
        struct SRender  { D3DRENDERSTATETYPE type; DWORD dwValue; };
        struct SStage   { DWORD dwStage; D3DTEXTURESTAGESTATETYPE type; DWORD dwValue; };
        struct SSampler { D3DSAMPLERSTATETYPE type; DWORD dwValue; };
        static const SRender  s_aRender[RENDERS];
        static const SStage   s_aStage[STAGES];
        static const SSampler s_aSampler[SAMPLERS];
        DWORD m_adwRender[RENDERS], m_adwStage[STAGES], m_adwSampler[SAMPLERS];
    };
    const CSheet::SRender CSheet::s_aRender[RENDERS] =
    {
        { D3DRS_ALPHABLENDENABLE, TRUE }, { D3DRS_SRCBLEND, D3DBLEND_SRCALPHA }, { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA }, { D3DRS_ALPHATESTENABLE, FALSE },
        { D3DRS_ZENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FOGENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE }, { D3DRS_SPECULARENABLE, FALSE },
    };
    const CSheet::SStage CSheet::s_aStage[STAGES] =
    {
        { 0, D3DTSS_COLOROP, D3DTOP_MODULATE }, { 0, D3DTSS_COLORARG1, D3DTA_TEXTURE }, { 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE },
        { 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2 }, { 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE }, { 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE },
        { 1, D3DTSS_COLOROP, D3DTOP_DISABLE }, { 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE },
    };
    const CSheet::SSampler CSheet::s_aSampler[SAMPLERS] =
    {
        { D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP }, { D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP },
        { D3DSAMP_MAGFILTER, D3DTEXF_LINEAR }, { D3DSAMP_MINFILTER, D3DTEXF_LINEAR }, { D3DSAMP_MIPFILTER, D3DTEXF_NONE },
    };

    bool Copy(IDirect3DSurface9* pFrom, IDirect3DTexture9* pTo)
    {
        IDirect3DSurface9* pSurface = NULL;
        const bool bDone = SUCCEEDED(pTo->GetSurfaceLevel(0, &pSurface)) && SUCCEEDED(s_pDevice->StretchRect(pFrom, NULL, pSurface, NULL, D3DTEXF_LINEAR));
        Drop(pSurface);
        return bDone;
    }

    // apSoft[0] smooth into apSoft[1]: the mean of nine places.
    void Soften(IDirect3DTexture9* (&apSoft)[2], UINT cx, UINT cy)
    {
        IDirect3DSurface9* pSurface = NULL;
        if ( FAILED(apSoft[1]->GetSurfaceLevel(0, &pSurface)) )
            return;
        s_pDevice->SetRenderTarget(0, pSurface);
        for ( int i = 0; i < 9; ++i )
            CSheet::Picture(apSoft[0], 1.0f / (i + 1), 1.0f, (i % 3 - 1) * 1.5f / cx, (i / 3 - 1) * 1.5f / cy, (float)cx, (float)cy);
        Drop(pSurface);
    }

    // What is on the screen now becomes the last picture.
    void TakePicture(IDirect3DSurface9* pBack)
    {
        s_bPicture = Copy(pBack, s_pOld);
        if ( !s_bPicture )
            return;
        IDirect3DSurface9* pSurface = NULL;
        IDirect3DSurface9* pDepth = NULL;
        D3DVIEWPORT9 view;
        s_pDevice->GetViewport(&view);
        s_pDevice->GetDepthStencilSurface(&pDepth);
        s_pDevice->SetDepthStencilSurface(NULL);        // it is as large as the screen and may have more samples
        {
            CSheet sheet;
            if ( SUCCEEDED(s_pOld->GetSurfaceLevel(0, &pSurface)) )
                Copy(pSurface, s_apQuarter[0]);
            Drop(pSurface);
            Soften(s_apQuarter, max(1u, s_cx / 4), max(1u, s_cy / 4));
            if ( SUCCEEDED(s_apQuarter[1]->GetSurfaceLevel(0, &pSurface)) )
                Copy(pSurface, s_apTiny[0]);
            Drop(pSurface);
            Soften(s_apTiny, max(1u, s_cx / 16), max(1u, s_cy / 16));
        }
        s_pDevice->SetRenderTarget(0, pBack);
        s_pDevice->SetDepthStencilSurface(pDepth);
        s_pDevice->SetViewport(&view);
        Drop(pDepth);
    }

    // Three layers of clouds that lie over the land: the camera flies through them, and they stay behind when it moves on.
    void DrawClouds(float fPart)
    {
        static const struct { float fHeight, fSize, fAlpha, fDriftX, fDriftZ; } s_aCloud[] =
            { { 760.0f, 1500.0f, 0.50f, 26.0f, 9.0f }, { 1240.0f, 2100.0f, 0.60f, 34.0f, -8.0f }, { 1690.0f, 2700.0f, 0.52f, 46.0f, 15.0f } };
        if ( s_fHeight < 500.0f )
            return;
        const DWORD dwTint = (DWORD)(s_afTint[0] * 255.0f) << 16 | (DWORD)(s_afTint[1] * 255.0f) << 8 | (DWORD)(s_afTint[2] * 255.0f);
        const float fTan = tanf(s_fFov * 0.5f * 0.017453292f), fAspect = (float)s_cx / s_cy;
        const float fUpX = sinf(s_fSkyYaw), fUpZ = cosf(s_fSkyYaw);     // the top and the right side of the screen on the map
        const float fRightX = fUpZ, fRightZ = -fUpX;
        const float fGone = s_fPan + PAN_REST * (1.0f - PanLeft());
        const float fClock = (float)fmod(NowMs() / 1000.0, 3600.0);
        CSheet::Address(D3DTADDRESS_WRAP);
        for ( int i = 0; i < _countof(s_aCloud); ++i )
        {
            const float fUnder = s_fHeight - s_aCloud[i].fHeight;       // how far under the camera it lies
            const float fInside = 1.0f - Clamp01(fabsf(fUnder) / 170.0f);
            if ( fInside > 0.0f )
                CSheet::Fill((DWORD)(Smooth(fInside) * fPart * 0.30f * 255.0f) << 24 | dwTint);
            if ( fUnder <= 8.0f )
                continue;
            const float fAlpha = Lerp(s_aCloud[i].fAlpha, 0.95f, s_fCover) * Between(0.0f, 300.0f, fUnder) * fPart;
            const float fHigh = fUnder * fTan / s_aCloud[i].fSize, fWide = fHigh * fAspect;
            const float u = (s_fWayX * fGone + s_aCloud[i].fDriftX * fClock) / s_aCloud[i].fSize + i * 0.37f;
            const float v = (s_fWayZ * fGone + s_aCloud[i].fDriftZ * fClock) / s_aCloud[i].fSize + i * 0.61f;
            float afUV[4][2];
            for ( int k = 0; k < 4; ++k )
            {
                const float fRight = k & 1 ? fWide : -fWide, fUp = k & 2 ? -fHigh : fHigh;
                afUV[k][0] = u + fRightX * fRight + fUpX * fUp;
                afUV[k][1] = v + fRightZ * fRight + fUpZ * fUp;
            }
            CSheet::Quad(s_pCloud, afUV, (DWORD)(fAlpha * 255.0f) << 24 | dwTint, true, (float)s_cx, (float)s_cy);
        }
    }

    // The last picture, getting softer while the time goes; fAlpha: how much of it lies over the frame.
    void DrawPicture(float fAlpha)
    {
        if ( s_bPlain )
        {
            CSheet::Picture(s_pOld, fAlpha);
            return;
        }
        static float s_fShown = 0.0f;                   // ms of the loading; the blur stays as it is afterwards
        if ( s_nState == WAY_LOADING )
            s_fShown = s_fSince;
        const float fSoft = Between(0.0f, 480.0f, s_fShown), fVerySoft = Between(350.0f, 1400.0f, s_fShown) * 0.9f;
        const float fZoom = 1.0f + (s_bFromTop ? 0.10f : 0.045f) * (1.0f - expf(-s_fShown / 2500.0f));
        float fU = 0.0f, fV = 0.0f;
        if ( s_bFromTop )
        {
            // It stays behind while the camera moves on to the new place.
            const float fTan = tanf(s_fTopFov * 0.5f * 0.017453292f), fHigh = max(500.0f, s_fTopHeight) * fTan * 2.0f;
            const float fGone = s_fPan + PAN_REST * (1.0f - PanLeft());
            fU = (s_fWayX * cosf(s_fTopYaw) - s_fWayZ * sinf(s_fTopYaw)) * fGone / (fHigh * s_cx / s_cy);
            fV = -(s_fWayX * sinf(s_fTopYaw) + s_fWayZ * cosf(s_fTopYaw)) * fGone / fHigh;
        }
        // Drawn over each other the three come out as their mean over the frame.
        const float fThird = fAlpha * fVerySoft;
        const float fSecond = fThird < 1.0f ? fAlpha * fSoft * (1.0f - fVerySoft) / (1.0f - fThird) : 0.0f;
        const float fLeft = (1.0f - fThird) * (1.0f - fSecond);
        const float fFirst = fLeft > 0.001f ? fAlpha * (1.0f - fSoft) * (1.0f - fVerySoft) / fLeft : 0.0f;
        CSheet::Address(s_bFromTop ? D3DTADDRESS_MIRROR : D3DTADDRESS_CLAMP);
        CSheet::Picture(s_pOld, fFirst, fZoom, fU, fV);
        CSheet::Picture(s_apQuarter[1], fSecond, fZoom, fU, fV);
        CSheet::Picture(s_apTiny[1], fThird, fZoom, fU, fV);
        CSheet::Fill((DWORD)(fAlpha * Between(0.0f, 900.0f, s_fShown) * (s_bFromTop ? 0.06f : 0.24f) * 255.0f) << 24);
    }

    // The name of the new place and a thin line that fills.
    void DrawWords(float fAlpha)
    {
        static float s_fIn = 0.0f;
        if ( s_nState == WAY_LOADING )
            s_fIn = Between(220.0f, 620.0f, s_fSince);
        fAlpha *= s_fIn;
        if ( fAlpha <= 0.01f || s_bPlain )
            return;
        const int cx = (int)s_cx, cy = (int)s_cy, nLetters = max(20, cy / 21), y = cy * 81 / 100;
        const DWORD dwAlpha = (DWORD)(fAlpha * 255.0f) << 24, dwShade = (DWORD)(fAlpha * 170.0f) << 24;
        if ( !s_strPlace.empty() )
        {
            HubPaint_Text(cx / 2 + 1, y + 2, s_strPlace.c_str(), HUB_FONT_TITLE, nLetters, dwShade, 1);
            HubPaint_Text(cx / 2, y, s_strPlace.c_str(), HUB_FONT_TITLE, nLetters, dwAlpha | 0xFFFFFF, 1);
        }
        const float fWide = cx * 0.20f, fHigh = max(3.0f, cy / 300.0f), x = (cx - fWide) * 0.5f, yLine = y + nLetters * 0.95f;
        const DWORD dwAccent = HubSkin_Get() ? HubSkin_Accent(HubSkin_Get()) & 0xFFFFFF : 0xE8C46A;
        HubPaint_Begin();
        HubPaint_Box(x - 1.0f, yLine - 1.0f, fWide + 2.0f, fHigh + 2.0f, fHigh * 0.5f + 1.0f, dwShade, dwShade);
        if ( s_fProgress > 0.01f )
            HubPaint_Box(x, yLine, fWide * s_fProgress, fHigh, fHigh * 0.5f, dwAlpha | HubPaint_Mix(dwAccent, 0xFFFFFF, 0.35f) & 0xFFFFFF, dwAlpha | dwAccent);
        HubPaint_End();
    }
}

// ---- the way ------------------------------------------------------------------------------------------------

bool HubTravel_Start(WORD wRegion)
{
    if ( HubLook_Get(LOOK_TRAVEL) != TRAVEL_SKY || !HubLook_InWorld() || !g_bAppActive || !g_pLocalPlayer || !g_pGameProcess
         || g_pGameProcess->m_bLoading || (g_World.m_wCurrentRegion & 0x8000) || s_nState != WAY_NONE || HubArena_IsOn() )
        return false;
    CGWnd::SetDragWindow(NULL);
    s_wRegion = wRegion;
    s_bSky = s_bFromTop = true;
    s_bTold = s_bPicture = s_bPlain = s_bWanted = false;
    s_fCover = s_fProgress = 0.0f;
    s_fRate = 1.0f;
    SetWay(wRegion);
    SetPlace(wRegion);
    TakeTint(1.0f);
    SetState(WAY_RISING);
    return true;
}

bool HubTravel_IsWaiting() { return s_nState == WAY_RISING || (s_nState == WAY_TOP && !s_bTold); }

bool HubTravel_IsUp(WORD* pwRegion)
{
    // Without a picture (the window lies behind others, the card has no room) the world goes as well.
    if ( s_nState != WAY_TOP || s_bTold || (!s_bPicture && s_fSince < 300.0f) )
        return false;
    s_bTold = true;
    *pwRegion = s_wRegion;
    return true;
}

void HubTravel_Leave(WORD wRegion)
{
    s_bWanted = false;
    if ( s_nState == WAY_TOP )
    {
        SetState(s_bPicture ? WAY_LOADING : WAY_NONE);
        return;
    }
    const bool bWorld = HubLook_Get(LOOK_TRAVEL) != TRAVEL_PICTURE && HubLook_InWorld() && g_bAppActive && g_pLocalPlayer
                        && g_pGameProcess && !g_pGameProcess->m_bLoading && g_pGameProcess->m_nState != CPSMission::STATE_CHARACTER_SELECT;
    SetState(WAY_NONE);
    s_bSky = s_bFromTop = s_bPlain = s_bPicture = false;
    s_fCover = s_fProgress = s_fPan = s_fPanSpeed = s_fWayX = s_fWayZ = 0.0f;
    if ( !bWorld )
        return;
    SetPlace(wRegion);
    TakeTint(1.0f);
    s_bWanted = true;
    g_pMainFrame->RenderProcess();                      // once more what is still there, without the windows
    s_bWanted = false;
    if ( s_bPicture )
        SetState(WAY_LOADING);
}

void HubTravel_Ready()
{
    const int nHow = HubLook_Get(LOOK_TRAVEL);
    if ( nHow == TRAVEL_PICTURE )
    {
        SetState(WAY_NONE);
        return;
    }
    if ( s_nState != WAY_LOADING || PictureAlpha() < 1.0f )
    {
        // The game's own loading picture is on the screen: it is the one that goes.
        SetState(WAY_NONE);
        s_bPicture = false;
        s_bWantAll = true;
        g_pMainFrame->RenderProcess();
        s_bWantAll = false;
        if ( !s_bPicture )
            return;
        s_bPlain = true;
        s_bFromTop = false;
        s_fCover = 0.0f;
        s_fPan = s_fPanSpeed = s_fWayX = s_fWayZ = 0.0f;
    }
    s_bSky = nHow == TRAVEL_SKY && !(g_wOriginRegionId & 0x8000) && !HubArena_IsOn();
    s_fRate = 1.0f;
    s_dwArrived = GetTickCount() | 1;
    SetState(WAY_ARRIVING);
}

void HubTravel_Stop()
{
    SetState(WAY_NONE);
    s_bPicture = s_bWanted = s_bWantAll = false;
}

void HubTravel_Tick()
{
    static double s_dLast = 0.0;
    const double dNow = NowMs();
    const float fReal = s_dLast > 0.0 ? (float)min(dNow - s_dLast, 1000.0) : 0.0f;
    s_dLast = dNow;
    if ( s_nState == WAY_NONE )
        return;
    const float fStep = min(fReal, 50.0f);              // the camera waits for a slow frame
    const bool bFlight = s_nState == WAY_RISING || s_nState == WAY_FALLING;
    s_fTime += fStep * (bFlight ? s_fRate : 1.0f);
    s_fSince += fReal;

    const bool bHidden = s_nState == WAY_LOADING || s_nState == WAY_ARRIVING;
    s_fCover = Clamp01(s_fCover + (bHidden && (s_bSky || s_bFromTop) ? fStep / 850.0f : s_bSky ? -fStep / 700.0f : 0.0f));
    if ( bHidden && s_bFromTop )
    {
        s_fPanSpeed = min(PAN_SPEED, s_fPanSpeed + PAN_SPEED * fStep / 600.0f);
        if ( s_fWayX != 0.0f || s_fWayZ != 0.0f )
            s_fPan += s_fPanSpeed * fStep / 1000.0f;
    }
    if ( s_nState == WAY_LOADING && g_pMainFrame )
        s_fProgress += (max(s_fProgress, Clamp01(g_pMainFrame->m_dwFrameUpdateRequest / 1000.0f)) - s_fProgress) * Clamp01(fReal / 140.0f);
    else if ( s_nState == WAY_ARRIVING )
        s_fProgress += (1.0f - s_fProgress) * Clamp01(fReal / 90.0f);
    if ( (s_nState == WAY_ARRIVING || s_nState == WAY_FALLING) && s_bSky )
    {
        TakeTint(Clamp01(fReal / 260.0f));
        float fTurn = fmodf(s_fYaw - s_fSkyYaw, 6.2831853f);
        fTurn += fTurn > 3.1415927f ? -6.2831853f : fTurn < -3.1415927f ? 6.2831853f : 0.0f;
        s_fSkyYaw += fTurn * Clamp01(fReal / 220.0f);
    }

    if ( bFlight )
    {
        // Every jump has its wind: higher up it is thinner.
        float fLeft = s_fTime;
        const SLeg* const pLeg = s_nState == WAY_RISING ? s_aUp : s_aDown;
        const int nLeg = LegAt(pLeg, &fLeft);
        if ( nLeg != s_nLeg )
        {
            s_nLeg = nLeg;
            const int nHigh = max(pLeg[nLeg].nFrom, pLeg[nLeg].nTo);
            if ( pLeg[nLeg].nFrom != pLeg[nLeg].nTo && (s_nState == WAY_RISING || fLeft < 200.0f) )
                Whoosh(0.62f + 0.10f * nHigh, (s_nState == WAY_RISING ? 0.92f : 0.84f) + 0.12f * nHigh);
        }
    }

    switch ( s_nState )
    {
    case WAY_RISING:
        if ( s_fTime >= LengthOf(s_aUp) )
        {
            SetState(WAY_TOP);
            s_bWanted = true;                           // the picture of this frame
        }
        break;
    case WAY_TOP:
        if ( s_fSince > 4000.0f )                       // nobody took the world away
            SetState(WAY_NONE);
        break;
    case WAY_LOADING:
        if ( s_fSince > PATIENCE + GIVES_WAY )
            SetState(WAY_NONE);
        break;
    case WAY_ARRIVING:
        // The first frames of a place make a lot for the first time.
        s_nGood = fReal < 70.0f ? s_nGood + 1 : 0;
        if ( (s_nGood >= 4 && s_fSince > 140.0f) || s_fSince > 1700.0f )
            SetState(s_bSky ? WAY_FALLING : WAY_FADING);
        break;
    case WAY_FALLING:
        if ( s_fTime >= LengthOf(s_aDown) )
            SetState(WAY_NONE);
        break;
    case WAY_FADING:
        if ( s_fTime >= FADES )
            SetState(WAY_NONE);
        break;
    default:
        break;
    }
}

bool HubTravel_IsSoft()             { return s_nState == WAY_LOADING; }
bool HubTravel_IsFlying()           { return IsAway(); }
bool HubTravel_HidesInterface()     { return WindowsPart() <= 0.0f; }

bool HubTravel_OnInput(const MSG* pMsg)
{
    if ( s_nState == WAY_NONE || s_nState == WAY_FADING )
        return false;
    const UINT n = pMsg->message;
    if ( n == WM_KEYUP || n == WM_SYSKEYUP || n == WM_LBUTTONUP || n == WM_RBUTTONUP || n == WM_MBUTTONUP || n == WM_MOUSEMOVE )
        return false;                                   // what was held before is let go
    if ( (n < WM_KEYFIRST || n > WM_KEYLAST) && (n < WM_MOUSEFIRST || n > WM_MOUSELAST) )
        return false;
    if ( (n == WM_KEYDOWN && !(pMsg->lParam & (1 << 30))) || n == WM_LBUTTONDOWN )
        s_fRate = 4.0f;
    return true;
}

bool HubTravel_Camera(SGFXCamera* pCamera)
{
    if ( !IsAway() )
        return false;
    const SPose own = { pCamera->fPitch, max(5.0f, pCamera->fDistance), pCamera->fFovDegrees, 0.0f };
    const bool bUp = s_nState == WAY_RISING || s_nState == WAY_TOP;
    const float fTime = s_nState == WAY_TOP ? LengthOf(s_aUp) : s_nState == WAY_ARRIVING ? 0.0f : s_fTime;
    const SPose pose = PoseAt(bUp, fTime, own, &s_fSpeed);
    if ( s_nState == WAY_TOP || s_nState == WAY_ARRIVING )
        s_fSpeed = 0.0f;
    pCamera->fPitch      = pose.fPitch;
    pCamera->fDistance   = pose.fDistance;
    pCamera->fFovDegrees = pose.fFov;
    pCamera->fYaw       += pose.fTurn;
    if ( !bUp )
    {
        // It comes from where the old place is.
        const float fBack = PAN_REST * PanLeft();
        pCamera->vLookAt.x -= s_fWayX * fBack;
        pCamera->vLookAt.z -= s_fWayZ * fBack;
    }
    pCamera->UpdateMatrices(TRUE);
    s_fHeight = pCamera->vEye.y - pCamera->vLookAt.y;
    s_fFov = pose.fFov;
    s_fYaw = pCamera->fYaw;
    if ( bUp )
    {
        s_fSkyYaw = s_fTopYaw = s_fYaw;
        s_fTopHeight = s_fHeight;
        s_fTopFov = s_fFov;
    }
    return true;
}

float HubTravel_Height() { return IsAway() ? max(0.0f, s_fHeight) : 0.0f; }

void HubTravel_Fog(float* pfStart, float* pfEnd)
{
    const float fHeight = HubTravel_Height(), f = Between(120.0f, 900.0f, fHeight);
    *pfStart = Lerp(*pfStart, max(*pfStart, fHeight * 1.05f), f);
    *pfEnd = Lerp(*pfEnd, max(*pfEnd, fHeight * 1.7f + 2600.0f), f);
}

// The world of this frame is drawn, its windows are not.
void HubTravel_Grab()
{
    s_bScene = false;
    if ( s_nState == WAY_NONE && !s_bWanted )
        return;
    const float fWindows = WindowsPart(), fBlur = Clamp01((fabsf(s_fSpeed) - 0.5f) / 9.0f);
    const bool bBlur = IsAway() && fBlur > 0.02f && !HubSpeed_IsFast();
    const bool bWindows = (s_nState == WAY_RISING || s_nState == WAY_FALLING) && fWindows > 0.0f && fWindows < 1.0f;
    if ( (!bBlur && !bWindows && !s_bWanted) || !Prepare() )
        return;
    IDirect3DSurface9* pBack = NULL;
    if ( FAILED(s_pDevice->GetRenderTarget(0, &pBack)) )
        return;
    if ( bBlur && Copy(pBack, s_pScene) )
    {
        // Away from the middle, the faster the longer: the mean of the picture in growing sizes.
        CSheet sheet;
        for ( int i = 1; i <= 6; ++i )
            CSheet::Picture(s_pScene, 1.0f / (i + 1), 1.0f + fBlur * 0.16f * i / 6.0f);
    }
    if ( bWindows )
        s_bScene = Copy(pBack, s_pScene);
    if ( s_bWanted )
    {
        s_bWanted = false;
        TakePicture(pBack);
    }
    Drop(pBack);
}

void HubTravel_Draw()
{
    if ( s_bWantAll )
    {
        s_bWantAll = false;
        IDirect3DSurface9* pBack = NULL;
        HubFlat_Flush();
        if ( Prepare() && SUCCEEDED(s_pDevice->GetRenderTarget(0, &pBack)) )
            TakePicture(pBack);
        Drop(pBack);
        return;
    }
    if ( s_nState == WAY_NONE || !Prepare() )
        return;
    const float fPicture = s_bPicture ? PictureAlpha() : 0.0f;
    {
        CSheet sheet;
        if ( s_bScene )
            CSheet::Picture(s_pScene, 1.0f - WindowsPart());
        if ( fPicture > 0.0f )
            DrawPicture(fPicture);
        // Under the roof of a dungeon they go with the picture of the sky.
        if ( s_bSky ? !(s_bPlain && s_nState == WAY_ARRIVING) : s_bFromTop )
            DrawClouds(s_nState == WAY_LOADING || !s_bSky ? fPicture : 1.0f);
    }
    s_bScene = false;
    if ( fPicture > 0.0f )
        DrawWords(fPicture);
}

void HubTravel_Release()
{
    Drop(s_pOld);
    Drop(s_pScene);
    for ( int i = 0; i < 2; ++i )
    {
        Drop(s_apQuarter[i]);
        Drop(s_apTiny[i]);
    }
    s_cx = s_cy = 0;
    s_bPicture = s_bScene = false;
    if ( s_nState == WAY_LOADING || s_nState == WAY_ARRIVING || s_nState == WAY_FADING )
        SetState(WAY_NONE);                             // the picture is lost, the game's own one shows
}

// ---- the loading --------------------------------------------------------------------------------------------

namespace
{
    double  s_dSpent = 0.0, s_dMay = 4.0;               // ms of this frame: spent on loading, allowed for it
    float   s_fFrame = 16.0f;                           // ms from the last frame to this one
    int     s_nMeasured = 0;                            // CHubLoads that live
    bool    s_bInSteps = false;

    enum { RING_LAND = 14, RING_MODELS = 8, RING_NEAR = 7 };        // blocks around a place

    struct SRing
    {
        int nDistance2, nX, nZ;
        bool operator<(const SRing& other) const { return nDistance2 < other.nDistance2; }
    };
    const std::vector<SRing>& Ring()                    // the nearest first
    {
        static std::vector<SRing> s_vec;
        if ( s_vec.empty() )
        {
            for ( int z = -RING_LAND; z <= RING_LAND; ++z )
                for ( int x = -RING_LAND; x <= RING_LAND; ++x )
                    if ( x * x + z * z <= RING_LAND * RING_LAND )
                    {
                        const SRing ring = { x * x + z * z, x, z };
                        s_vec.push_back(ring);
                    }
            std::stable_sort(s_vec.begin(), s_vec.end());
        }
        return s_vec;
    }

    // Where the player goes: what was learned, and the towns.
    struct SPlace { WORD wRegion; float x, z; int nVisits; };
    const SPlace s_aTown[] =
    {
        { 25000, 969.0f, 1369.0f, 0 }, { 26265, 957.0f, 1508.0f, 0 }, { 23687, 1138.0f, 153.0f, 0 }, { 27244, 270.0f, 1421.0f, 0 },
        { 26959, 950.0f, 1070.0f, 0 }, { 23088, 663.0f, 526.0f, 0 }, { 23603, 111.0f, 524.0f, 0 },
    };
    enum { MOST_PLACES = 12 };
    std::vector<SPlace> s_vecPlace;                     // the ones with the most visits first
    bool s_bPlacesRead = false;

    float DistanceOf(const SPlace& a, const SPlace& b)
    {
        const float x = ((int)LOBYTE(a.wRegion) - (int)LOBYTE(b.wRegion)) * 1920.0f + a.x - b.x;
        const float z = ((int)HIBYTE(a.wRegion) - (int)HIBYTE(b.wRegion)) * 1920.0f + a.z - b.z;
        return sqrtf(x * x + z * z);
    }
    bool HasMoreVisits(const SPlace& a, const SPlace& b) { return a.nVisits > b.nVisits; }

    void GetIniPath(wchar_t (&szOut)[MAX_PATH])
    {
        wchar_t szExe[MAX_PATH] = { 0 };
        GetModuleFileNameW(NULL, szExe, MAX_PATH - 1);
        if ( wchar_t* pSlash = wcsrchr(szExe, L'\\') )
            pSlash[1] = 0;
        swprintf_s(szOut, L"%sSetting\\HubGoruntu.ini", szExe);
    }

    void ReadPlaces()
    {
        if ( s_bPlacesRead )
            return;
        s_bPlacesRead = true;
        wchar_t szPath[MAX_PATH], szKey[16], szLine[96];
        GetIniPath(szPath);
        for ( int i = 0; i < MOST_PLACES; ++i )
        {
            swprintf_s(szKey, L"Yer%d", i);
            GetPrivateProfileStringW(L"Gezi", szKey, L"", szLine, _countof(szLine), szPath);
            int nRegion = 0, nX = 0, nZ = 0, nVisits = 0;
            if ( swscanf_s(szLine, L"%d,%d,%d,%d", &nRegion, &nX, &nZ, &nVisits) != 4 || nRegion <= 0 || nRegion >= 0x8000 )
                continue;
            const SPlace place = { (WORD)nRegion, (float)nX, (float)nZ, max(1, nVisits) };
            s_vecPlace.push_back(place);
        }
        std::stable_sort(s_vecPlace.begin(), s_vecPlace.end(), HasMoreVisits);
    }

    void WritePlaces()
    {
        wchar_t szPath[MAX_PATH], szKey[16], szLine[96];
        GetIniPath(szPath);
        for ( size_t i = 0; i < s_vecPlace.size(); ++i )
        {
            swprintf_s(szKey, L"Yer%d", (int)i);
            swprintf_s(szLine, L"%d,%d,%d,%d", s_vecPlace[i].wRegion, (int)s_vecPlace[i].x, (int)s_vecPlace[i].z, s_vecPlace[i].nVisits);
            WritePrivateProfileStringW(L"Gezi", szKey, szLine, szPath);
        }
    }

    // A place that stays in memory: the blocks it holds and how far around it is loaded.
    struct SHold
    {
        SPlace              place;
        int                 nX, nZ;                     // its block on the map
        size_t              iNext;                      // in Ring()
        SBlockCache*        pBlock;                     // the block of iNext, once it is held
        std::vector<DWORD>  vecKey;                     // of the blocks
    };
    std::vector<SHold>  s_vecHold;
    std::vector<DWORD>  s_vecLetGo;                     // blocks nobody wants to hold any more
    bool                s_bPlan = false;                // the places are to be chosen again
    int                 s_nPlanned = -1;
    int                 s_nAroundX = -1, s_nAroundZ = -1;
    size_t              s_iAround = 0;
    double              s_dNextPiece = 0.0;

    void BlockOf(const SPlace& place, int* pnX, int* pnZ)
    {
        *pnX = LOBYTE(place.wRegion) * SRegionCache::kCellsPerSide + (int)place.x / SBlockCache::kBlockSize;
        *pnZ = HIBYTE(place.wRegion) * SRegionCache::kCellsPerSide + (int)place.z / SBlockCache::kBlockSize;
    }

    bool IsOnMap(int nX, int nZ)
    {
        return nX >= 0 && nZ >= 0 && nX < SRegionCache::kCellsPerSide * g_World.m_nMapWidth && nZ < SRegionCache::kCellsPerSide * g_World.m_nMapHeight;
    }

    void LetGo(DWORD dwKey)
    {
        SBlockCache* const pBlock = g_World.m_blockCache.FindValue(dwKey);
        if ( !pBlock || pBlock->nHeld <= 0 )
            return;
        --pBlock->nHeld;
        g_World.m_blockCache.Release(dwKey);
    }

    // The next small piece of a block that is so far (squared, in blocks) from the middle; false: it has everything.
    bool LoadPiece(SBlockCache* pBlock, int nDistance2)
    {
        SRegionCache* const pRegion = pBlock->pRegion;
        if ( !pRegion->texture.IsLoaded() && !pRegion->texture.IsLoading() )
        {
            pRegion->LoadTerrainTexture(g_World.m_dwObjectContext);
            return true;
        }
        const int nLayer = g_World.GetLayerAt(nDistance2);
        if ( g_World.m_bTerrainEnabled && !pBlock->apLayer[nLayer] )
        {
            pBlock->BuildTerrainLayer(nLayer);
            return true;
        }
        if ( !pBlock->bAlphaBuilt )
        {
            pBlock->BuildAlphaTexture();
            return true;
        }
        if ( nDistance2 > RING_MODELS * RING_MODELS )
            return false;
        return pBlock->PrepareOne(SRegionCell::PREPARED_DUNGEONS) || pBlock->PrepareOne(SRegionCell::PREPARED_OBJECTS) || pRegion->PrepareOneObject()
               || (nDistance2 < RING_NEAR * RING_NEAR && pBlock->PrepareOne(SRegionCell::PREPARED_NEAR_OBJECTS));
    }

    // The towns and places that are worth to be there: the most visited ones, then the nearest towns.
    void Plan(const SPlace& here)
    {
        static const int s_anPlaces[4] = { 0, 1, 3, 8 };
        const int nWanted = s_anPlaces[max(0, min(3, HubLook_Get(LOOK_KEEP)))];
        s_nPlanned = HubLook_Get(LOOK_KEEP);
        s_bPlan = false;
        ReadPlaces();
        std::vector<SPlace> vec(s_vecPlace), vecTown(s_aTown, s_aTown + _countof(s_aTown));
        while ( !vecTown.empty() )
        {
            size_t iBest = 0;
            for ( size_t i = 1; i < vecTown.size(); ++i )
                if ( DistanceOf(vecTown[i], here) < DistanceOf(vecTown[iBest], here) )
                    iBest = i;
            vec.push_back(vecTown[iBest]);
            vecTown.erase(vecTown.begin() + iBest);
        }
        std::vector<SPlace> vecWanted;
        for ( size_t i = 0; i < vec.size() && (int)vecWanted.size() < nWanted; ++i )
        {
            bool bKnown = DistanceOf(vec[i], here) < 2600.0f;           // around the player everything is loaded anyway
            for ( size_t k = 0; k < vecWanted.size() && !bKnown; ++k )
                bKnown = DistanceOf(vec[i], vecWanted[k]) < 2600.0f;
            if ( !bKnown )
                vecWanted.push_back(vec[i]);
        }
        for ( size_t i = s_vecHold.size(); i-- > 0; )
        {
            bool bWanted = false;
            for ( size_t k = 0; k < vecWanted.size() && !bWanted; ++k )
                if ( DistanceOf(vecWanted[k], s_vecHold[i].place) < 600.0f )
                {
                    vecWanted.erase(vecWanted.begin() + k);
                    bWanted = true;
                }
            if ( bWanted )
                continue;
            s_vecLetGo.insert(s_vecLetGo.end(), s_vecHold[i].vecKey.begin(), s_vecHold[i].vecKey.end());
            s_vecHold.erase(s_vecHold.begin() + i);
        }
        for ( size_t i = 0; i < vecWanted.size(); ++i )
        {
            SHold hold;
            hold.place = vecWanted[i];
            hold.iNext = 0;
            hold.pBlock = NULL;
            BlockOf(hold.place, &hold.nX, &hold.nZ);
            s_vecHold.push_back(hold);
        }
    }

    // A bit more of one of them; false: all of it is there.
    bool StepHold(SHold& hold, double dEnd)
    {
        const std::vector<SRing>& vecRing = Ring();
        for ( ; hold.iNext < vecRing.size(); ++hold.iNext )
        {
            const SRing& ring = vecRing[hold.iNext];
            if ( !hold.pBlock )
            {
                const int nX = hold.nX + ring.nX, nZ = hold.nZ + ring.nZ;
                if ( !IsOnMap(nX, nZ) )
                    continue;
                const DWORD dwKey = (DWORD)nZ << 20 | (DWORD)nX << 8;
                hold.pBlock = g_World.m_blockCache.Acquire(dwKey);
                if ( !hold.pBlock )
                    continue;
                ++hold.pBlock->nHeld;
                hold.vecKey.push_back(dwKey);
                if ( NowMs() > dEnd )
                    return true;
            }
            while ( LoadPiece(hold.pBlock, ring.nDistance2) )
                if ( NowMs() > dEnd )
                    return true;
            hold.pBlock = NULL;
        }
        return false;
    }

    // What lies behind the player's back: it would be loaded in the moment they turn around.
    bool StepAround(double dEnd)
    {
        const std::vector<SRing>& vecRing = Ring();
        for ( int nLook = 0; s_iAround < vecRing.size() && vecRing[s_iAround].nDistance2 <= RING_MODELS * RING_MODELS; ++s_iAround )
        {
            const SRing& ring = vecRing[s_iAround];
            const int nX = s_nAroundX + ring.nX, nZ = s_nAroundZ + ring.nZ;
            if ( !IsOnMap(nX, nZ) )
                continue;
            const DWORD dwKey = (DWORD)nZ << 20 | (DWORD)nX << 8;
            SBlockCache* const pBlock = g_World.m_blockCache.Acquire(dwKey);
            if ( !pBlock )
                continue;
            bool bEnough = false;
            while ( !bEnough && LoadPiece(pBlock, ring.nDistance2) )
                bEnough = NowMs() > dEnd;
            g_World.m_blockCache.Release(dwKey);
            if ( bEnough || ++nLook >= 40 )
                return true;
        }
        return false;
    }
}

CHubLoad::CHubLoad()
{
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    m_nBegan = s_nMeasured++ ? 0 : n.QuadPart;          // one in another one is counted already
}

CHubLoad::~CHubLoad()
{
    --s_nMeasured;
    if ( !m_nBegan )
        return;
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    s_dSpent += (now.QuadPart - m_nBegan) * 1000.0 / frequency.QuadPart;
}

void HubTravel_OpenFrame()
{
    static double s_dLast = 0.0;
    const double dNow = NowMs();
    s_fFrame = s_dLast > 0.0 ? (float)min(dNow - s_dLast, 1000.0) : 16.0f;
    s_dLast = dNow;
    s_bInSteps = HubLook_Get(LOOK_TRAVEL) != TRAVEL_PICTURE && HubLook_InWorld() && g_pGameProcess && !g_pGameProcess->m_bLoading;
    // A piece that took longer is paid for by the next frames.
    s_dSpent = max(0.0, min(s_dSpent - s_dMay, 3.0 * s_dMay));
    s_dMay = s_nState == WAY_ARRIVING ? 30.0 : s_nState == WAY_FALLING ? 7.0
             : s_dwArrived && GetTickCount() - s_dwArrived < 3500 ? 10.0 : s_fFrame > 40.0f ? 2.5 : 4.0;
}

bool HubTravel_HasTime() { return !s_bInSteps || s_dSpent < s_dMay; }

DWORD HubTravel_Keep(DWORD nBase, size_t nNow)
{
    static const DWORD s_anMore[4] = { 0, 1000, 3000, 8000 };
    const DWORD nMore = FreeMemory() < 1200 ? 0 : s_anMore[max(0, min(3, HubLook_Get(LOOK_KEEP)))];
    const DWORD nWanted = nBase + nMore;
    return nNow > nWanted ? max(nWanted, (DWORD)nNow - 6) : nWanted;    // a few of them in a frame
}

void HubTravel_Idle()
{
    static D3DXVECTOR3 s_vLast(0.0f, 0.0f, 0.0f);
    static DWORD s_dwMoved = 0;
    if ( !g_pLocalPlayer || !g_pGameProcess || g_pGameProcess->m_bLoading )
        return;
    for ( int i = 0; i < 6 && !s_vecLetGo.empty(); ++i )
    {
        const DWORD dwKey = s_vecLetGo.back();
        s_vecLetGo.pop_back();
        LetGo(dwKey);
    }
    const DWORD dwNow = GetTickCount();
    const D3DXVECTOR3& vPlayer = g_pLocalPlayer->m_vWorldPos;
    if ( fabsf(vPlayer.x - s_vLast.x) + fabsf(vPlayer.z - s_vLast.z) > 0.5f )
        s_dwMoved = dwNow;
    s_vLast = vPlayer;

    if ( s_nState != WAY_NONE || (g_World.m_wCurrentRegion & 0x8000) || !g_bAppActive || s_dSpent > 0.0 || s_fFrame > 45.0f
         || dwNow - s_dwArrived < 4000 || NowMs() < s_dNextPiece )
        return;
    const DWORD nFree = FreeMemory();
    if ( nFree < 1500 && !s_vecHold.empty() )
    {
        // Something else on the computer needs it: one place goes, the least visited one.
        s_vecLetGo.insert(s_vecLetGo.end(), s_vecHold.back().vecKey.begin(), s_vecHold.back().vecKey.end());
        s_vecHold.pop_back();
        s_dNextPiece = NowMs() + 3000.0;
        return;
    }
    if ( nFree < 1800 )
        return;
    const SPlace here = { g_wOriginRegionId, vPlayer.x, vPlayer.z, 0 };
    const double dBegan = NowMs();
    const bool bStands = dwNow - s_dwMoved > 1500;
    bool bWorked = false;

    if ( HubLook_Get(LOOK_TRAVEL) != TRAVEL_PICTURE )
    {
        int nX, nZ;
        BlockOf(here, &nX, &nZ);
        if ( nX != s_nAroundX || nZ != s_nAroundZ )
        {
            s_nAroundX = nX;
            s_nAroundZ = nZ;
            s_iAround = 0;
        }
        bWorked = StepAround(dBegan + 0.7);
    }
    if ( s_bPlan || s_nPlanned != HubLook_Get(LOOK_KEEP) )
        Plan(here);
    // The far places only while the player stands: nobody waits for them.
    if ( !bWorked && bStands && nFree > 2500 )
        for ( size_t i = 0; i < s_vecHold.size() && !bWorked; ++i )
            bWorked = StepHold(s_vecHold[i], dBegan + 0.7);
    const double dTook = NowMs() - dBegan;
    s_dNextPiece = dBegan + dTook + (bWorked ? max(12.0, dTook * (bStands ? 4.0 : 11.0)) : 250.0);
}

void HubTravel_Arrived(WORD wRegion, float x, float z)
{
    s_dwArrived = GetTickCount() | 1;
    s_bPlan = true;
    s_nAroundX = -1;
    if ( wRegion & 0x8000 )
        return;
    ReadPlaces();
    const SPlace here = { wRegion, x, z, 1 };
    size_t i = 0;
    while ( i < s_vecPlace.size() && DistanceOf(s_vecPlace[i], here) > 1300.0f )
        ++i;
    if ( i < s_vecPlace.size() )
    {
        const int nVisits = min(100000, s_vecPlace[i].nVisits + 1);
        s_vecPlace[i] = here;
        s_vecPlace[i].nVisits = nVisits;
    }
    else
    {
        if ( s_vecPlace.size() >= MOST_PLACES )
            s_vecPlace.pop_back();
        s_vecPlace.push_back(here);
    }
    std::stable_sort(s_vecPlace.begin(), s_vecPlace.end(), HasMoreVisits);
    WritePlaces();
}

void HubTravel_DropAll()
{
    for ( size_t i = 0; i < s_vecHold.size(); ++i )
        for ( size_t k = 0; k < s_vecHold[i].vecKey.size(); ++k )
            LetGo(s_vecHold[i].vecKey[k]);
    for ( size_t i = 0; i < s_vecLetGo.size(); ++i )
        LetGo(s_vecLetGo[i]);
    s_vecHold.clear();
    s_vecLetGo.clear();
    s_bPlan = true;
    s_nAroundX = -1;
}
