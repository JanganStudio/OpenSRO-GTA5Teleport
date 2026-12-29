#pragma once

#include <windows.h>

struct SGFXCamera;

// Not in the original: from one place to another without the loading picture (LOOK_TRAVEL).
//
// TRAVEL_SKY: the camera leaves the player in three jumps up into the sky, looking down; the last picture from there
// stays under drifting clouds while the new place is loaded behind it, and the camera comes down to the player the same
// way. Under a roof (dungeons) there is no sky, there it is as TRAVEL_SOFT: the last picture of the old place stays, soft
// and a little darker, and the new place shows through it slowly. TRAVEL_PICTURE is the game's own loading picture, which
// also comes when a loading takes too long.
enum { TRAVEL_PICTURE, TRAVEL_SOFT, TRAVEL_SKY, TRAVELS };

// ---- the way ------------------------------------------------------------------------------------------------

bool  HubTravel_Start(WORD wRegion);                    // the server wants the world emptied: true, the camera goes up first
bool  HubTravel_IsWaiting();                            // .. and the messages of the new place wait until it is there
bool  HubTravel_IsUp(WORD* pwRegion);                   // once: now the world may go
void  HubTravel_Leave(WORD wRegion);                    // the loading begins (CPSMission::ShowRegionLoadingScreen)
void  HubTravel_Ready();                                // everything is loaded, the loading picture is still there
void  HubTravel_Stop();                                 // the game is left
void  HubTravel_Tick();                                 // once a frame, also while it loads
bool  HubTravel_IsSoft();                               // this loading runs behind a picture of the old place
bool  HubTravel_IsFlying();                             // the camera is not the game's: no names
bool  HubTravel_HidesInterface();
bool  HubTravel_OnInput(const MSG* pMsg);               // true: nobody else gets it
bool  HubTravel_Camera(SGFXCamera* pCamera);            // comes with the game's; true: it is another one now
float HubTravel_Height();                               // of the camera over the player, 0: the game's own
void  HubTravel_Fog(float* pfStart, float* pfEnd);
void  HubTravel_Grab();                                 // the world is drawn, the windows are not
void  HubTravel_Draw();                                 // over the finished picture
void  HubTravel_Release();                              // before a device reset

// ---- the loading --------------------------------------------------------------------------------------------

// What a frame may spend on loading (not while the loading picture is there). What is far away waits for the next frame.
void  HubTravel_OpenFrame();
bool  HubTravel_HasTime();

class CHubLoad                                          // measures a loading for as long as it lives
{
public:
    CHubLoad();
    ~CHubLoad();
private:
    LONGLONG m_nBegan;
};

// LOOK_KEEP: how many blocks of the land stay loaded that nobody sees; nBase is the game's own number, nNow what is there.
DWORD HubTravel_Keep(DWORD nBase, size_t nNow);
// In quiet moments the land around the player and the towns are loaded, a small piece at a time.
void  HubTravel_Idle();
void  HubTravel_Arrived(WORD wRegion, float x, float z);        // the player was put here
void  HubTravel_DropAll();                                      // before the world goes
