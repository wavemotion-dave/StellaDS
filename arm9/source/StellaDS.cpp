// =====================================================================================================
// Stella DS/DSi Pheonix Edition - Improved Version by Dave Bernazzani (wavemotion)
//
// Copyright (c) 2020-2026 by Dave Bernazzani
//
// Copying and distribution of this emulator, it's source code and associated
// readme files, with or without modification, are permitted in any medium without
// royalty provided this copyright notice is used and wavemotion-dave (Phoenix-Edition),
// Alekmaul (original port) are thanked profusely along with the entire Stella Team.
//
// The StellaDS emulator is offered as-is, without any warranty.
// =====================================================================================================
#include <nds.h>
#include <nds/fifomessages.h>

#include<stdio.h>

#include <fat.h>
#include <dirent.h>
#include <unistd.h>

#include "StellaDS.h"

#include "printf.h"
#include "bgBottom.h"
#include "bgTop.h"
#include "bgFileSel.h"
#include "bgPaddles.h"
#include "bgKeypad.h"
#include "bgDualKeypad.h"
#include "bgStarRaiders.h"
#include "bgInstructions.h"

#include "clickNoQuit_wav.h"
#include "clickQuit_wav.h"

#include "Console.hxx"
#include "SaveKey.hxx"
#include "AtariVox.hxx"
#include "AtariVoxProfile.hxx"

#include "TIASound.hxx"
#include "Event.hxx"
#include "StellaEvent.hxx"
#include "EventHandler.hxx"
#include "Cart.hxx"
#include "highscore.h"
#include "config.h"
#include "instructions.h"
#include "screenshot.h"
#include "savestate.h"
#include "Thumbulator.hxx"
#include "TIA.hxx"

#define VERSION "8.4"

#define MAX_RESISTANCE  1030000
#define MIN_RESISTANCE  70000

#if ATARIVOX_PROFILE
static AtariVoxProfile::Percentages avoxCpu = {0, 0, 0};
#endif
enum { GameLoadStackSize = 32 * 1024, GameLoadStackGuard = 256 };
static const uInt32 GameLoadStackMarker = 0x534A5354;
extern "C" uInt32 __dtcm_end[], __sp_usr[];
extern "C" bool dsLoadGameWithStack(char* filename, void* stackTop);

uInt16 atari_frames=0;

uInt8 bInitialDiffSet = 0;

uInt8 tv_type_requested = NTSC;

uInt8 gSaveKeyEEWritten = false;
uInt8 gSaveKeyIsDirty = false;

uInt16 mySoundFreq = 20933;

#define MAX_DEBUG 40
Int32 debug[MAX_DEBUG]={0};
char DEBUG_DUMP = 0;
char my_filename[MAX_FILE_NAME_LEN+1] = {0};

FICA2600 vcsromlist[MAX_ROMS_PER_DIRECTORY];
uInt16 countvcs=0, ucFicAct=0;

static short bShowKeyboard = false;
static short bShowPaddles = false;
static short bShowInfo = false;

Console* theConsole = (Console*) NULL;

int bg0, bg0b, bg1b;
uInt16 emuState;

uint8 sound_buffer[SOUND_SIZE]  __attribute__ ((aligned (4)))  = {0};  // Can't be placed in fast memory as ARM7 needs to access it...
uint16 *aptr                    __attribute__((section(".dtcm"))) = (uint16*)((uint32)&sound_buffer[0] + 0xA000000);
uint16 *bptr                    __attribute__((section(".dtcm"))) = (uint16*)((uint32)&sound_buffer[2] + 0xA000000);
uint8  bHaltEmulation           __attribute__((section(".dtcm"))) = 0;
uint8  bScreenRefresh           __attribute__((section(".dtcm"))) = 0;
uInt32 gAtariFrames             __attribute__((section(".dtcm"))) = 0;
uInt32 gTotalAtariFrames = 0;

static uInt8 full_speed=0;
static uInt8 fpsDisplay = false;

uInt16 last_keys_pressed,keys_touch=0, console_color=1, romSel;

char szName[MAX_FILE_NAME_LEN+1];
char szName2[MAX_FILE_NAME_LEN+1];

int getMemUsed(void)      // returns the amount of used memory in bytes
{
    struct mallinfo mi = mallinfo();
    return mi.uordblks;
}

char dbgbuf[36];
static void DumpDebugData(void)
{
    extern uInt32 gTotalSystemCycles;
    extern uInt16 gPC;

#ifdef CPU_PROFILER
    int j=0;
    for (int i=0; i<256; i++)
    {
        if (profiler[i] > 10000000)
        {
            debug[j] = profiler[i];
            debug[20+j] = i;
            j++;
        }
    }
#endif

    for (int i=0; i<17; i++)
    {
        sprintf(dbgbuf, "%02d: %-10u %08X %02d: %04X", i, debug[i], debug[i], i+20, debug[20+i]);
        dsPrintValue(0,2+i,0, dbgbuf);
    }
    uInt8 idx = 19;
    sprintf(dbgbuf, "Build Date:    %-11s V%s",    __DATE__, VERSION);
    dsPrintValue(0, idx++, 0, dbgbuf);
    sprintf(dbgbuf, "CPU Mode:      %-18s",        isDSiMode() ? "DSI 134MHz 16MB":"DS 67MHz 4 MB");
    dsPrintValue(0, idx++, 0, dbgbuf);
    sprintf(dbgbuf, "Memory Used:   %-9d BYTES  ", getMemUsed());
    dsPrintValue(0, idx++, 0, dbgbuf);
    sprintf(dbgbuf, "CY:%-11u FR:%-7uPC:%04X", gTotalSystemCycles, gTotalAtariFrames, gPC);
    dsPrintValue(0,idx++,0, dbgbuf);
    sprintf(dbgbuf, "%32s", myCartInfo.md5);
    dsPrintValue(0,idx++,0, dbgbuf);
}


// --------------------------------------------------------------------------------------
// Color fading effect
void FadeToColor(unsigned char ucSens, unsigned short ucBG, unsigned char ucScr, unsigned char valEnd, unsigned char uWait)
{
  unsigned short ucFade;
  unsigned char ucBcl;

  // Fade-out the main screen
  if (ucScr & 0x01) REG_BLDCNT=ucBG;
  if (ucScr & 0x02) REG_BLDCNT_SUB=ucBG;
  if (ucSens == 1) {
    for(ucFade=0;ucFade<valEnd;ucFade++) {
      if (ucScr & 0x01) REG_BLDY=ucFade;
      if (ucScr & 0x02) REG_BLDY_SUB=ucFade;
      for (ucBcl=0;ucBcl<uWait;ucBcl++) {
        swiWaitForVBlank();
      }
    }
  }
  else {
    for(ucFade=16;ucFade>valEnd;ucFade--) {
      if (ucScr & 0x01) REG_BLDY=ucFade;
      if (ucScr & 0x02) REG_BLDY_SUB=ucFade;
      for (ucBcl=0;ucBcl<uWait;ucBcl++) {
        swiWaitForVBlank();
      }
    }
  }
}

inline void ShowStatusLine(void)
{
    if (myCartInfo.tv_type == PAL)
    {
        dsPrintValue(29,0,0, (full_speed ? (char *)" FS" : (char *)"PAL"));
    }
    else
    {
        dsPrintValue(29,0,0, (full_speed ? (char *)" FS" : (char *)"   "));
    }
}

volatile uInt16 ds_vblank_count __attribute__((section(".dtcm"))) = 0;
#define VCOUNT *((u16*)(0x4000006))
ITCM_CODE void irqVCount(void)
{
    AVOX_PROFILE_SCOPE(Other);
    ds_vblank_count++; // This is our key to DS 'True Sync' at 60Hz.
}


Int16 temp_shift __attribute__((section(".dtcm"))) = 0;
uInt8 shiftTime;
ITCM_CODE void vblankIntr()
{
    AVOX_PROFILE_SCOPE(Other);
    if (bScreenRefresh || temp_shift)
    {
        REG_BG3PD = ((100 / myCartInfo.yScale)  << 8) | (100 % myCartInfo.yScale);
        REG_BG3Y = (myCartInfo.yOffset + temp_shift) << 8;
        REG_BG3X = (myCartInfo.xOffset)<<8;
        REG_BG3PA = (((A26_VID_WIDTH / 256) << 8) | (A26_VID_WIDTH % 256)) - myCartInfo.xStretch;
        bScreenRefresh = 0;
    }

    if (temp_shift)
    {
        ++shiftTime;
        if (shiftTime > 40)
        {
            if (temp_shift < 0) temp_shift++; else temp_shift--;
            if (temp_shift == 0)
            {
                shiftTime = 0;
                bScreenRefresh = 1; // Force the next vBlank interrupt to put screen right
            }
        }
    }

    // -----------------------------------------------------------------------------------
    // This is a nice speedup so we don't have to check for too many cycles as part of
    // the main M6502 execute() loop. We can just check periodically once per DS frame.
    // -----------------------------------------------------------------------------------
    if (gSystemCycles & 0x8000) // 32K cycles is enough... force break
    {
        extern int *stack_executionStatus;
        *stack_executionStatus |= 0x01; // Stop Bit
    }
}

// --------------------------------------------------------------------------------------
void dsInitScreenMain(void)
{
    // Init the VSYNC and enable VBLANK interrupts.
    SetYtrigger(160); //trigger a bit before the actual Vertical Blank so we can start drawing a new frame
    irqSet(IRQ_VCOUNT, irqVCount);
    irqEnable(IRQ_VCOUNT);
    irqSet(IRQ_VBLANK, vblankIntr);
    irqEnable(IRQ_VBLANK);

    vramSetBankD(VRAM_D_LCD );    // Not using this for video but 128K of faster RAM always useful! Mapped at 0x06860000 - Unused
    vramSetBankE(VRAM_E_LCD );    // Not using this for video but 64K of faster RAM always useful!  Mapped at 0x06880000 - We use 112K of this as a buffer for Screenshots
    vramSetBankF(VRAM_F_LCD );    // Not using this for video but 16K of faster RAM always useful!  Mapped at 0x06890000
    vramSetBankG(VRAM_G_LCD );    // Not using this for video but 16K of faster RAM always useful!  Mapped at 0x06894000
    vramSetBankH(VRAM_H_LCD );    // Not using this for video but 32K of faster RAM always useful!  Mapped at 0x06898000
    vramSetBankI(VRAM_I_LCD );    // Not using this for video but 16K of faster RAM always useful!  Mapped at 0x068A0000 - 1K used for the TIA Sample Extender, 2K for TIA sound buffer

    WAITVBL;
}

void dsInitTimer(void)
{
    TIMER0_DATA=0;
    TIMER0_CR=TIMER_ENABLE|TIMER_DIV_1024;
}

void dsInitPalette(void)
{
    // Init DS Specific palette
    const uInt32* gamePalette = theTIA.palette();
    for(uInt32 i = 0; i < 256; i++)
    {
        uInt8 r, g, b;

        r = (uInt8) ((gamePalette[i] & 0x00ff0000) >> 19);
        g = (uInt8) ((gamePalette[i] & 0x0000ff00) >> 11);
        b = (uInt8) ((gamePalette[i] & 0x000000ff) >> 3);

        BG_PALETTE[i]=RGB15(r,g,b);
    }
}

void dsWarnIncompatibileCart(void)
{
    dsPrintValue(5,0,0, (char*)"CART TYPE NOT SUPPORTED");
    bHaltEmulation = 1; // And force the game to not run
}

void dsPrintCartType(char *type, int size)
{
    if (DEBUG_DUMP)
    {
        sprintf(dbgbuf, "%s %dK [%d]", type, size/1024, cartDriver);
        dsPrintValue(16-(strlen(dbgbuf)/2),0,0, (char*)dbgbuf);
    }
}

void dsSpeechProgress(void* context, unsigned completed, unsigned total)
{
    unsigned percent = completed * 100 / total;
    if (completed && percent == (completed - 1) * 100 / total) return;
    char message[32];
    const char* label = context ? static_cast<const char*>(context) : "Preparing speech...";
    snprintf(message, sizeof message, "%s %3u%%", label, percent);
    dsPrintValue(0,0,0, message);
    if (completed == total)
        dsPrintValue(0,0,0, (char*)"                               ");
}

void dsSpeechStorageError()
{
    dsPrintValue(0,0,0, (char*)"CACHE STORAGE ERROR");
    for (unsigned i = 0; i < 60; ++i) { WAITVBL; }
    dsPrintValue(0,0,0, (char*)"                               ");
}

void dsSpeechCacheTimeout()
{
    dsPrintValue(0,0,0, (char*)"CACHE TIMEOUT - USING FULL");
    for (unsigned i = 0; i < 60; ++i) { WAITVBL; }
    dsPrintValue(0,0,0, (char*)"                                ");
}

void dsShowScreenEmu(void)
{
  videoSetMode(MODE_5_2D);
  vramSetBankA(VRAM_A_MAIN_BG_0x06000000);  // The main emulated (top screen) display.
  vramSetBankB(VRAM_B_MAIN_BG_0x06060000);  // This is where we will put our frame buffers to aid DMA Copy routines...

  bg0 = bgInit(3, BgType_Bmp8, BgSize_B8_256x256, 0,0);
  memset((void*)0x06000000, 0x00, 128*1024);

  REG_BG3PA = (((A26_VID_WIDTH / 256) << 8) | (A26_VID_WIDTH % 256)) - myCartInfo.xStretch;
  REG_BG3PB = 0; REG_BG3PC = 0;
  REG_BG3PD = ((100 / myCartInfo.yScale)  << 8) | (100 % myCartInfo.yScale) ;
  REG_BG3X = (myCartInfo.xOffset)<<8;
  REG_BG3Y = (myCartInfo.yOffset)<<8;

  ShowStatusLine();

  bScreenRefresh = 1;
  swiWaitForVBlank();
}

void dsShowScreenPaddles(void)
{
  decompress(bgPaddlesTiles, bgGetGfxPtr(bg0b), LZ77Vram);
  decompress(bgPaddlesMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
  dmaCopy((void *) bgPaddlesPal,(u16*) BG_PALETTE_SUB,256*2);
  unsigned short dmaVal = *(bgGetMapPtr(bg1b) +31*32);
  dmaFillWords(dmaVal | (dmaVal<<16),(void*) bgGetMapPtr(bg1b),32*24*2);
  swiWaitForVBlank();
}

void dsShowScreenKeypad(void)
{
  if (myCartInfo.controllerType == CTR_STARRAID)
  {
    decompress(bgStarRaidersTiles, bgGetGfxPtr(bg0b), LZ77Vram);
    decompress(bgStarRaidersMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
    dmaCopy((void *) bgStarRaidersPal,(u16*) BG_PALETTE_SUB,256*2);
  }
  else if (myCartInfo.controllerType == CTR_KEYBOARD1)
  {
    decompress(bgDualKeypadTiles, bgGetGfxPtr(bg0b), LZ77Vram);
    decompress(bgDualKeypadMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
    dmaCopy((void *) bgDualKeypadPal,(u16*) BG_PALETTE_SUB,256*2);
  }
  else
  {
    decompress(bgKeypadTiles, bgGetGfxPtr(bg0b), LZ77Vram);
    decompress(bgKeypadMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
    dmaCopy((void *) bgKeypadPal,(u16*) BG_PALETTE_SUB,256*2);
  }
  unsigned short dmaVal = *(bgGetMapPtr(bg1b) +31*32);
  dmaFillWords(dmaVal | (dmaVal<<16),(void*) bgGetMapPtr(bg1b),32*24*2);
  swiWaitForVBlank();
}

void dsDisplayButton(unsigned char button)
{
  unsigned short *ptrBg1 = bgGetMapPtr(bg0b) +32*26;
  unsigned short *ptrBg0 = bgGetMapPtr(bg0b);
  uInt8 i;

  switch (button) {
    case 0: // ON/OFF
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+4) = *(ptrBg1+(0+i)*32+0);
        *(ptrBg0+(4+i)*32+5) = *(ptrBg1+(0+i)*32+1);
      }
      break;
    case 1: // ON/OFF
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+4) = *(ptrBg1+(0+i)*32+2);
        *(ptrBg0+(4+i)*32+5) = *(ptrBg1+(0+i)*32+3);
      }
      break;
    case 2: // BW/Color
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+9) = *(ptrBg1+(0+i)*32+4);
        *(ptrBg0+(4+i)*32+10) = *(ptrBg1+(0+i)*32+5);
      }
      break;
    case 3: // BW/Color
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+9) = *(ptrBg1+(0+i)*32+6);
        *(ptrBg0+(4+i)*32+10) = *(ptrBg1+(0+i)*32+7);
      }
      break;

    case 4: // Select
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+22) = *(ptrBg1+(0+i)*32+8);
        *(ptrBg0+(4+i)*32+23) = *(ptrBg1+(0+i)*32+9);
      }
      break;
    case 5: // Select
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+22) = *(ptrBg1+(0+i)*32+10);
        *(ptrBg0+(4+i)*32+23) = *(ptrBg1+(0+i)*32+11);
      }
      break;
    case 6: // Reset
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+27) = *(ptrBg1+(0+i)*32+12);
        *(ptrBg0+(4+i)*32+28) = *(ptrBg1+(0+i)*32+13);
      }
      break;
    case 7: // Reset
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+27) = *(ptrBg1+(0+i)*32+14);
        *(ptrBg0+(4+i)*32+28) = *(ptrBg1+(0+i)*32+15);
      }
      break;
    case 8: // PAL<> NTSC
      // No longer used...
      break;
    case 9: // PAL<> NTSC
      // No longer used...
      break;

    case 10: // Left Difficulty - B
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+14) = *(ptrBg1+(0+i)*32+4);
        *(ptrBg0+(4+i)*32+15) = *(ptrBg1+(0+i)*32+5);
      }
      break;
    case 11: // Left Difficulty - A
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+14) = *(ptrBg1+(0+i)*32+6);
        *(ptrBg0+(4+i)*32+15) = *(ptrBg1+(0+i)*32+7);
      }
      break;

    case 12: // Right Difficulty - B
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+17) = *(ptrBg1+(0+i)*32+8);
        *(ptrBg0+(4+i)*32+18) = *(ptrBg1+(0+i)*32+9);
      }
      break;
    case 13: // Right Difficulty - A
      for (i=0;i<4;i++) {
        *(ptrBg0+(4+i)*32+17) = *(ptrBg1+(0+i)*32+10);
        *(ptrBg0+(4+i)*32+18) = *(ptrBg1+(0+i)*32+11);
      }
      break;

    case 14: // Flicker Free - ON
      for (i=0;i<4;i++) {
        *(ptrBg0+(22)*32+(27+i)) = *(ptrBg1+(2)*32+(16+i));
        *(ptrBg0+(23)*32+(27+i)) = *(ptrBg1+(3)*32+(16+i));
      }
      break;
    case 15: // Flicker Free - OFF (normal mode)
      for (i=0;i<4;i++) {
        *(ptrBg0+(22)*32+(27+i)) = *(ptrBg1+(0)*32+(16+i));
        *(ptrBg0+(23)*32+(27+i)) = *(ptrBg1+(1)*32+(16+i));
      }
      break;

    case 16: // Sound - ON
      for (i=0;i<4;i++) {
        *(ptrBg0+(19)*32+(27+i)) = *(ptrBg1+(2)*32+(16+i));
        *(ptrBg0+(20)*32+(27+i)) = *(ptrBg1+(3)*32+(16+i));
      }
      break;
    case 17: // Sound - OFF
      for (i=0;i<4;i++) {
        *(ptrBg0+(19)*32+(27+i)) = *(ptrBg1+(0)*32+(16+i));
        *(ptrBg0+(20)*32+(27+i)) = *(ptrBg1+(1)*32+(16+i));
      }
      break;
  }
  swiWaitForVBlank();
}

void dsShowScreenMain(bool bFull)
{
  // Init BG mode for 16 bits colors
  if (bFull)
  {
      videoSetMode(MODE_0_2D | DISPLAY_BG0_ACTIVE );
      videoSetModeSub(MODE_0_2D | DISPLAY_BG0_ACTIVE | DISPLAY_BG1_ACTIVE);
      vramSetBankA(VRAM_A_MAIN_BG); vramSetBankC(VRAM_C_SUB_BG);
      bg0 = bgInit(0, BgType_Text8bpp, BgSize_T_256x256, 31,0);
      bg0b = bgInitSub(0, BgType_Text8bpp, BgSize_T_256x256, 31,0);
      bg1b = bgInitSub(1, BgType_Text8bpp, BgSize_T_256x256, 30,0);
      bgSetPriority(bg0b,1);bgSetPriority(bg1b,0);

      decompress(bgTopTiles, bgGetGfxPtr(bg0), LZ77Vram);
      decompress(bgTopMap, (void*) bgGetMapPtr(bg0), LZ77Vram);
      dmaCopy((void *) bgTopPal,(u16*) BG_PALETTE,256*2);
  }

  decompress(bgBottomTiles, bgGetGfxPtr(bg0b), LZ77Vram);
  decompress(bgBottomMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
  dmaCopy((void *) bgBottomPal,(u16*) BG_PALETTE_SUB,256*2);
  unsigned short dmaVal = *(bgGetMapPtr(bg1b) +31*32);
  dmaFillWords(dmaVal | (dmaVal<<16),(void*) bgGetMapPtr(bg1b),32*24*2);

  REG_BLDCNT=0; REG_BLDCNT_SUB=0; REG_BLDY=0; REG_BLDY_SUB=0;

  dsDisplayButton(3-console_color);
  dsDisplayButton(10+myCartInfo.left_difficulty);
  dsDisplayButton(12+myCartInfo.right_difficulty);
  ShowStatusLine();

  swiWaitForVBlank();
}


void dsFreeEmu(void)
{
  // Stop timer of sound
  TIMER2_CR=0; irqDisable(IRQ_TIMER2);

  if (theConsole)
    delete theConsole;
}

static bool dsReadSoundState(EmuSoundState& state)
{
    static u16 sequence = 0;
    sequence = (sequence + 1) & 0x3FFF;
    if (!fifoSendValue32(FIFO_USER_01,
        EMU_SOUND_QUERY_TAG | ((u32)sequence << 16) | EMUARM7_QUERY_SND))
    {
        fprintf(stderr, "Audio: unable to request ARM7 sound state\n");
        return false;
    }
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        if (fifoCheckDatamsg(FIFO_USER_01))
        {
            const int length = fifoCheckDatamsgLength(FIFO_USER_01);
            const int received = fifoGetDatamsg(FIFO_USER_01, sizeof state, (u8*)&state);
            if (length == sizeof state && received == sizeof state)
            {
                if (state.request == sequence) return true;
                fprintf(stderr, "Audio: discarded stale ARM7 sound-state response\n");
                continue;
            }
            fprintf(stderr, "Audio: invalid ARM7 sound-state response (%d bytes)\n", length);
            return false;
        }
        swiWaitForVBlank();
    }
    fprintf(stderr, "Audio: ARM7 sound-state request timed out\n");
    return false;
}

static void dsStartGameSound(const EmuSoundState* before)
{
    EmuSoundState after, restored;
    const bool haveAfter = dsReadSoundState(after);
    const u32 alias = isDSiMode() ? 0xA000000 : 0x00400000;
    const bool pointersChanged =
        aptr != (uint16*)((u32)&sound_buffer[0] + alias) ||
        bptr != (uint16*)((u32)&sound_buffer[2] + alias);
    const bool messageErrors = before && haveAfter && before->errors != after.errors;

    // Blocking storage I/O must not leave the boot-time audio setup as a dependency.
    soundEnable();
    const bool configured = dsInstallSoundEmuFIFO();
    bool verified = false;
    if (configured)
    {
        for (unsigned attempt = 0; attempt < 3; ++attempt)
        {
            if (!dsReadSoundState(restored)) break;
            if (emuSoundStateReady(&restored, (u32)sound_buffer) &&
                (!haveAfter || restored.configuration == after.configuration + 1))
            {
                verified = true;
                break;
            }
            swiWaitForVBlank();
        }
    }
    if (!verified)
    {
        fprintf(stderr, "Audio: ARM7 playback setup could not be verified\n");
        dsPrintValue(0,0,0, (char*)"AUDIO INIT FAILED");
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
    }
    else if (pointersChanged || messageErrors)
    {
        fprintf(stderr, "Audio state changed during loading: pointers=%u bad_messages=%u\n",
                pointersChanged, messageErrors);
        dsPrintValue(0,0,0, (char*)(pointersChanged ? "AUDIO POINTER ERROR" :
            "AUDIO FIFO MESSAGE ERROR"));
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
    }
    else if (!haveAfter || !before)
    {
        dsPrintValue(0,0,0, (char*)"AUDIO STATE READ FAILED");
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
    }
    dsPrintValue(0,0,0, (char*)"                               ");
}

static bool dsLoadGameImpl(char *filename)
{
  unsigned int buffer_size=0;
  const size_t filenameLength = strlen(filename);
  if (filenameLength > MAX_FILE_NAME_LEN)
  {
      fprintf(stderr, "ROM path exceeds %d characters\n", MAX_FILE_NAME_LEN);
      dsPrintValue(3,0,0, (char*)"ROM PATH TOO LONG");
      for (int i = 0; i < 12; ++i) { WAITVBL; }
      dsPrintValue(3,0,0, (char*)"                 ");
      return false;
  }
  for (size_t i=0; i<=filenameLength; i++)
  {
      my_filename[i] = tolower(filename[i]);
  }
  my_filename[MAX_FILE_NAME_LEN] = 0;

  // Load the file
  FILE *romfile = fopen(filename, "rb");
  if (romfile != NULL)
  {
    // Free buffer if needed
    TIMER2_CR=0; irqDisable(IRQ_TIMER2);

    // Clear out debug information for new game
    memset(debug, 0x00, sizeof(debug));

    extern uInt8 OptionPage;
    OptionPage = 0;

    if (theConsole)
    {
      delete theConsole;
    }

    fseek(romfile, 0, SEEK_END);
    buffer_size = ftell(romfile);
    if (buffer_size <= MAX_CART_FILE_SIZE)
    {
        memset(cart_buffer, 0xFF, MAX_CART_FILE_SIZE);
        rewind(romfile);
        fread(cart_buffer, buffer_size, 1, romfile);
        fclose(romfile);

        EmuSoundState soundBefore;
        const bool haveSoundBefore = dsReadSoundState(soundBefore);

        // Init the emulation
        theConsole = new Console((const uInt8*) cart_buffer, buffer_size, filename);
        dsInitPalette();

        memset(sound_buffer, 0x00, SOUND_SIZE);
        dsStartGameSound(haveSoundBefore ? &soundBefore : NULL);

        TIMER2_DATA = TIMER_FREQ((myCartInfo.soundQuality == SOUND_WAVE) ? (mySoundFreq+75) : mySoundFreq); // For Wave Direct we run a little faster so as always to keep sampling ahead of TIA output
        TIMER2_CR = TIMER_DIV_1 | TIMER_IRQ_REQ | TIMER_ENABLE;
        if (myCartInfo.soundQuality == SOUND_WAVE)
        {
            irqSet(IRQ_TIMER2, Tia_process_wave);
        }
        else
        {
            irqSet(IRQ_TIMER2, Tia_process);
        }

        if (myCartInfo.soundQuality)
        {
            irqEnable(IRQ_TIMER2);
            fifoSendValue32(FIFO_USER_01,(1<<16) | (127) | SOUND_SET_VOLUME);
        }
        else    // Mute
        {
            irqDisable(IRQ_TIMER2);
            fifoSendValue32(FIFO_USER_01,(1<<16) | (0) | SOUND_SET_VOLUME);
        }

        // Center all paddles...
        theConsole->fakePaddleResistance = ((MAX_RESISTANCE+MIN_RESISTANCE)/2);
        myStellaEvent.set(Event::PaddleZeroResistance,  theConsole->fakePaddleResistance);
        myStellaEvent.set(Event::PaddleOneResistance,   theConsole->fakePaddleResistance);
        myStellaEvent.set(Event::PaddleTwoResistance,   theConsole->fakePaddleResistance);
        myStellaEvent.set(Event::PaddleThreeResistance, theConsole->fakePaddleResistance);

        // Make sure the difficulty switches are set right on loding
        bInitialDiffSet = true;

        // Always color TV to start...
        myStellaEvent.set(Event::ConsoleColor, 1);
        myStellaEvent.set(Event::ConsoleBlackWhite, 0);

        TIMER0_CR=0;
        TIMER0_DATA=0;
        TIMER0_CR=TIMER_ENABLE|TIMER_DIV_1024;
        atari_frames=0;
        gAtariFrames = 0;
        gTotalAtariFrames = 0;

        return true;
    }
    else return false;
  }
  return false;
}

extern "C" bool dsLoadGameOnMainStack(char* filename, uintptr_t oldStack)
{
    const uintptr_t start = reinterpret_cast<uintptr_t>(__dtcm_end);
    if (oldStack < start || oldStack > reinterpret_cast<uintptr_t>(__sp_usr) ||
        (oldStack & 7))
    {
        fprintf(stderr, "Game load: invalid original stack boundary\n");
        dsPrintValue(0,0,0, (char*)"INVALID LOAD STACK");
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
        return false;
    }
    volatile uInt32* const guard = __dtcm_end;
    const unsigned words = (oldStack - start) / sizeof *guard;
    // The suspended DTCM stack is unused while loading, including by IRQ callbacks.
    for (unsigned i = 0; i < words; ++i) guard[i] = GameLoadStackMarker;
    const bool loaded = dsLoadGameImpl(filename);
    bool intact = true;
    for (unsigned i = 0; i < words; ++i)
        if (guard[i] != GameLoadStackMarker) { intact = false; break; }
    if (!intact)
    {
        TIMER2_CR = 0;
        irqDisable(IRQ_TIMER2);
        fprintf(stderr, "Game load: suspended DTCM stack guard was overwritten\n");
        dsPrintValue(0,0,0, (char*)"DTCM STACK GUARD ERROR");
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
        return false;
    }
    return loaded;
}

__attribute__((noinline)) bool dsLoadGame(char* filename)
{
    uInt32* const stack = static_cast<uInt32*>(malloc(GameLoadStackSize));
    if (!stack)
    {
        fprintf(stderr, "Game load: unable to allocate main-RAM loading stack\n");
        dsPrintValue(0,0,0, (char*)"NO GAME LOAD STACK MEMORY");
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
        return false;
    }
    const unsigned words = GameLoadStackSize / sizeof *stack;
    const unsigned guardWords = GameLoadStackGuard / sizeof *stack;
    for (unsigned i = 0; i < guardWords; ++i) stack[i] = GameLoadStackMarker;
    const bool loaded = dsLoadGameWithStack(filename, stack + words);
    bool intact = true;
    for (unsigned i = 0; i < guardWords; ++i)
        if (stack[i] != GameLoadStackMarker) { intact = false; break; }
    free(stack);
    if (!intact)
    {
        TIMER2_CR = 0;
        irqDisable(IRQ_TIMER2);
        fprintf(stderr, "Game load: main-RAM stack guard was overwritten\n");
        dsPrintValue(0,0,0, (char*)"GAME LOAD STACK OVERFLOW");
        for (unsigned frame = 0; frame < 60; ++frame) swiWaitForVBlank();
        return false;
    }
    return loaded;
}

unsigned int dsReadPad(void)
{
    unsigned short keys_pressed, ret_keys_pressed;

    do {
        keys_pressed = keysCurrent();
    } while ((keys_pressed & (KEY_LEFT | KEY_RIGHT | KEY_DOWN | KEY_UP | KEY_A | KEY_B | KEY_L | KEY_R))==0);
    ret_keys_pressed = keys_pressed;

    do {
        keys_pressed = keysCurrent();
    } while ((keys_pressed & (KEY_LEFT | KEY_RIGHT | KEY_DOWN | KEY_UP | KEY_A | KEY_B | KEY_L | KEY_R))!=0);

    return ret_keys_pressed;
}

bool dsWaitOnQuit(void)
{
  u8 bRet=false, bDone=false;
  unsigned short keys_pressed;
  unsigned short posdeb=0;

  decompress(bgFileSelTiles, bgGetGfxPtr(bg0b), LZ77Vram);
  decompress(bgFileSelMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
  dmaCopy((void *) bgFileSelPal,(u16*) BG_PALETTE_SUB,256*2);
  unsigned short dmaVal = *(bgGetMapPtr(bg1b) +31*32);
  dmaFillWords(dmaVal | (dmaVal<<16),(void*) bgGetMapPtr(bg1b),32*24*2);

  strcpy(szName,"Quit StellaDS?");
  dsPrintValue(16-strlen(szName)/2,3,0,szName);
  sprintf(szName,"%s","A TO CONFIRM, B TO GO BACK");
  dsPrintValue(16-strlen(szName)/2,23,0,szName);

  while(!bDone)
  {
    strcpy(szName,"          YES          ");
    dsPrintValue(5,10+0,(posdeb == 0 ? 1 :  0),szName);
    strcpy(szName,"          NO           ");
    dsPrintValue(5,14+1,(posdeb == 2 ? 1 :  0),szName);
    swiWaitForVBlank();

    // Check pad
    keys_pressed=dsReadPad();
    if (keys_pressed & KEY_UP) {
      if (posdeb) posdeb-=2;
    }
    if (keys_pressed & KEY_DOWN) {
      if (posdeb<1) posdeb+=2;
    }
    if (keys_pressed & KEY_A) {
      bRet = (posdeb ? false : true);
      bDone = true;
    }
    if (keys_pressed & KEY_B) {
      bDone = true;
    }
  }

  dsShowScreenMain(false);

  return bRet;
}

#define CRC32_POLY 0x04C11DB7

const u32 crc32_table[256] = {
    0x00000000, 0x77073096, 0xEE0E612C, 0x990951BA, 0x076DC419, 0x706AF48F, 0xE963A535, 0x9E6495A3,  //   0 [0x00 .. 0x07]
    0x0EDB8832, 0x79DCB8A4, 0xE0D5E91E, 0x97D2D988, 0x09B64C2B, 0x7EB17CBD, 0xE7B82D07, 0x90BF1D91,  //   8 [0x08 .. 0x0F]
    0x1DB71064, 0x6AB020F2, 0xF3B97148, 0x84BE41DE, 0x1ADAD47D, 0x6DDDE4EB, 0xF4D4B551, 0x83D385C7,  //  16 [0x10 .. 0x17]
    0x136C9856, 0x646BA8C0, 0xFD62F97A, 0x8A65C9EC, 0x14015C4F, 0x63066CD9, 0xFA0F3D63, 0x8D080DF5,  //  24 [0x18 .. 0x1F]
    0x3B6E20C8, 0x4C69105E, 0xD56041E4, 0xA2677172, 0x3C03E4D1, 0x4B04D447, 0xD20D85FD, 0xA50AB56B,  //  32 [0x20 .. 0x27]
    0x35B5A8FA, 0x42B2986C, 0xDBBBC9D6, 0xACBCF940, 0x32D86CE3, 0x45DF5C75, 0xDCD60DCF, 0xABD13D59,  //  40 [0x28 .. 0x2F]
    0x26D930AC, 0x51DE003A, 0xC8D75180, 0xBFD06116, 0x21B4F4B5, 0x56B3C423, 0xCFBA9599, 0xB8BDA50F,  //  48 [0x30 .. 0x37]
    0x2802B89E, 0x5F058808, 0xC60CD9B2, 0xB10BE924, 0x2F6F7C87, 0x58684C11, 0xC1611DAB, 0xB6662D3D,  //  56 [0x38 .. 0x3F]
    0x76DC4190, 0x01DB7106, 0x98D220BC, 0xEFD5102A, 0x71B18589, 0x06B6B51F, 0x9FBFE4A5, 0xE8B8D433,  //  64 [0x40 .. 0x47]
    0x7807C9A2, 0x0F00F934, 0x9609A88E, 0xE10E9818, 0x7F6A0DBB, 0x086D3D2D, 0x91646C97, 0xE6635C01,  //  72 [0x48 .. 0x4F]
    0x6B6B51F4, 0x1C6C6162, 0x856530D8, 0xF262004E, 0x6C0695ED, 0x1B01A57B, 0x8208F4C1, 0xF50FC457,  //  80 [0x50 .. 0x57]
    0x65B0D9C6, 0x12B7E950, 0x8BBEB8EA, 0xFCB9887C, 0x62DD1DDF, 0x15DA2D49, 0x8CD37CF3, 0xFBD44C65,  //  88 [0x58 .. 0x5F]
    0x4DB26158, 0x3AB551CE, 0xA3BC0074, 0xD4BB30E2, 0x4ADFA541, 0x3DD895D7, 0xA4D1C46D, 0xD3D6F4FB,  //  96 [0x60 .. 0x67]
    0x4369E96A, 0x346ED9FC, 0xAD678846, 0xDA60B8D0, 0x44042D73, 0x33031DE5, 0xAA0A4C5F, 0xDD0D7CC9,  // 104 [0x68 .. 0x6F]
    0x5005713C, 0x270241AA, 0xBE0B1010, 0xC90C2086, 0x5768B525, 0x206F85B3, 0xB966D409, 0xCE61E49F,  // 112 [0x70 .. 0x77]
    0x5EDEF90E, 0x29D9C998, 0xB0D09822, 0xC7D7A8B4, 0x59B33D17, 0x2EB40D81, 0xB7BD5C3B, 0xC0BA6CAD,  // 120 [0x78 .. 0x7F]
    0xEDB88320, 0x9ABFB3B6, 0x03B6E20C, 0x74B1D29A, 0xEAD54739, 0x9DD277AF, 0x04DB2615, 0x73DC1683,  // 128 [0x80 .. 0x87]
    0xE3630B12, 0x94643B84, 0x0D6D6A3E, 0x7A6A5AA8, 0xE40ECF0B, 0x9309FF9D, 0x0A00AE27, 0x7D079EB1,  // 136 [0x88 .. 0x8F]
    0xF00F9344, 0x8708A3D2, 0x1E01F268, 0x6906C2FE, 0xF762575D, 0x806567CB, 0x196C3671, 0x6E6B06E7,  // 144 [0x90 .. 0x97]
    0xFED41B76, 0x89D32BE0, 0x10DA7A5A, 0x67DD4ACC, 0xF9B9DF6F, 0x8EBEEFF9, 0x17B7BE43, 0x60B08ED5,  // 152 [0x98 .. 0x9F]
    0xD6D6A3E8, 0xA1D1937E, 0x38D8C2C4, 0x4FDFF252, 0xD1BB67F1, 0xA6BC5767, 0x3FB506DD, 0x48B2364B,  // 160 [0xA0 .. 0xA7]
    0xD80D2BDA, 0xAF0A1B4C, 0x36034AF6, 0x41047A60, 0xDF60EFC3, 0xA867DF55, 0x316E8EEF, 0x4669BE79,  // 168 [0xA8 .. 0xAF]
    0xCB61B38C, 0xBC66831A, 0x256FD2A0, 0x5268E236, 0xCC0C7795, 0xBB0B4703, 0x220216B9, 0x5505262F,  // 176 [0xB0 .. 0xB7]
    0xC5BA3BBE, 0xB2BD0B28, 0x2BB45A92, 0x5CB36A04, 0xC2D7FFA7, 0xB5D0CF31, 0x2CD99E8B, 0x5BDEAE1D,  // 184 [0xB8 .. 0xBF]
    0x9B64C2B0, 0xEC63F226, 0x756AA39C, 0x026D930A, 0x9C0906A9, 0xEB0E363F, 0x72076785, 0x05005713,  // 192 [0xC0 .. 0xC7]
    0x95BF4A82, 0xE2B87A14, 0x7BB12BAE, 0x0CB61B38, 0x92D28E9B, 0xE5D5BE0D, 0x7CDCEFB7, 0x0BDBDF21,  // 200 [0xC8 .. 0xCF]
    0x86D3D2D4, 0xF1D4E242, 0x68DDB3F8, 0x1FDA836E, 0x81BE16CD, 0xF6B9265B, 0x6FB077E1, 0x18B74777,  // 208 [0xD0 .. 0xD7]
    0x88085AE6, 0xFF0F6A70, 0x66063BCA, 0x11010B5C, 0x8F659EFF, 0xF862AE69, 0x616BFFD3, 0x166CCF45,  // 216 [0xD8 .. 0xDF]
    0xA00AE278, 0xD70DD2EE, 0x4E048354, 0x3903B3C2, 0xA7672661, 0xD06016F7, 0x4969474D, 0x3E6E77DB,  // 224 [0xE0 .. 0xE7]
    0xAED16A4A, 0xD9D65ADC, 0x40DF0B66, 0x37D83BF0, 0xA9BCAE53, 0xDEBB9EC5, 0x47B2CF7F, 0x30B5FFE9,  // 232 [0xE8 .. 0xEF]
    0xBDBDF21C, 0xCABAC28A, 0x53B39330, 0x24B4A3A6, 0xBAD03605, 0xCDD70693, 0x54DE5729, 0x23D967BF,  // 240 [0xF0 .. 0xF7]
    0xB3667A2E, 0xC4614AB8, 0x5D681B02, 0x2A6F2B94, 0xB40BBE37, 0xC30C8EA1, 0x5A05DF1B, 0x2D02EF8D,  // 248 [0xF8 .. 0xFF]
};

// --------------------------------------------------
// Compute the CRC of a memory buffer of any size...
// --------------------------------------------------
u32 getCRC32(u8 *buf, int size)
{
    u32 crc = 0xFFFFFFFF;

    for (int i=0; i < size; i++)
    {
        crc = (crc >> 8) ^ crc32_table[(crc & 0xFF) ^ (u8)buf[i]];
    }

    return ~crc;
}

#define MAX_FAVS  1024

typedef struct
{
  u32   name_hash;  // Repurpose the lower bit for love vs like
} Favorites_t;

Favorites_t myFavs[MAX_FAVS]; // Total of 4K of space with 32 bit hash

// --------------------------------------------------------------
// Provide an array of filename hashes to store game "Favorites"
// --------------------------------------------------------------
void LoadFavorites(void)
{
    memset(myFavs, 0x00, sizeof(myFavs));
    FILE *fp = fopen("/data/StellaDS.fav", "rb");
    if (fp)
    {
        fread(&myFavs, sizeof(myFavs), 1, fp);
        fclose(fp);
    }
}

void SaveFavorites(void)
{
    // --------------------------------------------------
    // Now save the favorites file out o the SD card...
    // --------------------------------------------------
    DIR* dir = opendir("/data");
    if (dir)
    {
        closedir(dir);  // directory exists.
    }
    else
    {
        mkdir("/data", 0777);   // Doesn't exist - make it...
    }

    FILE *fp = fopen("/data/StellaDS.fav", "wb");
    if (fp)
    {
        fwrite(&myFavs, sizeof(myFavs), 1, fp);
        fclose(fp);
    }
}

u8 IsFavorite(char *name)
{
    u32 filename_crc32 = getCRC32((u8 *)name, strlen(name));

    for (int i=0; i<MAX_FAVS; i++)
    {
        if ((myFavs[i].name_hash & 0xFFFFFFFE) == (filename_crc32 & 0xFFFFFFFE)) return (1 + (myFavs[i].name_hash&1));
    }
    return 0;
}

void ToggleFavorite(char *name)
{
    int firstZero = 0;
    u32 filename_crc32 = getCRC32((u8 *)name, strlen(name));

    for (int i=0; i<MAX_FAVS; i++)
    {
        // We use the lower bit of the filename hash (CRC32) as the flag for 'like' vs 'love'
        // Basically there are 3 states:
        //    - No hash found... not a favorite
        //    - Hash found with lower bit 0... Love
        //    - Hash found with lower bit 1... Like
        if ((myFavs[i].name_hash & 0xFFFFFFFE) == (filename_crc32 & 0xFFFFFFFE))
        {
            if ((myFavs[i].name_hash & 1) == 0)
            {
                myFavs[i].name_hash |= 1;
                return;
            }
            else
            {
                myFavs[i].name_hash = 0x00000000;
                return;
            }
        }

        if (myFavs[i].name_hash == 0x00000000)
        {
            if (!firstZero) firstZero = i;
        }
    }

    myFavs[firstZero].name_hash = (filename_crc32 & 0xFFFFFFFE);
}


void dsDisplayFiles(unsigned int NoDebGame,u32 ucSel)
{
  u16 ucBcl,ucGame;

  // Display all games if possible
  unsigned short dmaVal = *(bgGetMapPtr(bg1b) +31*32);
  dmaFillWords(dmaVal | (dmaVal<<16),(void*) (bgGetMapPtr(bg1b)),32*24*2);
  sprintf(szName,"%04d/%04d GAMES",(int)(1+ucSel+NoDebGame),countvcs);
  dsPrintValue(16-strlen(szName)/2,3,0,szName);
  dsPrintValue(31,5,0,(char *) (NoDebGame>0 ? "<" : " "));
  dsPrintValue(31,22,0,(char *) (NoDebGame+14<countvcs ? ">" : " "));
  sprintf(szName,"%s","A=RUN Y=HALT B=BACK SELECT=FAV");
  dsPrintValue(16-strlen(szName)/2,23,0,szName);
  for (ucBcl=0;ucBcl<17; ucBcl++) {
    ucGame= ucBcl+NoDebGame;
    if (ucGame < countvcs)
    {
      strcpy(szName,vcsromlist[ucGame].filename);
      szName[29]='\0';
      if (vcsromlist[ucGame].directory)
      {
        szName[27]='\0';
        sprintf(szName2,"[%s]",szName);
        dsPrintValue(0,5+ucBcl,(ucSel == ucBcl ? 1 :  0),szName2);
      }
      else
      {
        dsPrintValue(1,5+ucBcl,(ucSel == ucBcl ? 1 : 0),szName);
        if (IsFavorite(vcsromlist[ucGame].filename))
        {
            dsPrintValue(0,5+ucBcl,(IsFavorite(vcsromlist[ucGame].filename) == 1) ? 1:0,(char*)"\\");
        }
        else
        {
            dsPrintValue(0,5+ucBcl,0,(char*)" ");
        }
      }
    }
  }
}



unsigned int dsWaitForRom(void)
{
  u8 bDone=false, bRet=false;
  u16 ucHaut=0x00, ucBas=0x00,ucSHaut=0x00, ucSBas=0x00, romSelected= 0, firstRomDisplay=0,nbRomPerPage, uNbRSPage;
  u8 uLenFic=0, ucFlip=0, ucFlop=0;

  decompress(bgFileSelTiles, bgGetGfxPtr(bg0b), LZ77Vram);
  decompress(bgFileSelMap, (void*) bgGetMapPtr(bg0b), LZ77Vram);
  dmaCopy((void *) bgFileSelPal,(u16*) BG_PALETTE_SUB,256*2);
  unsigned short dmaVal = *(bgGetMapPtr(bg1b) +31*32);
  dmaFillWords(dmaVal | (dmaVal<<16),(void*) bgGetMapPtr(bg1b),32*24*2);

  nbRomPerPage = (countvcs>=17 ? 17 : countvcs);
  uNbRSPage = (countvcs>=5 ? 5 : countvcs);
  if (ucFicAct>countvcs-nbRomPerPage)
  {
    firstRomDisplay=countvcs-nbRomPerPage;
    romSelected=ucFicAct-countvcs+nbRomPerPage;
  }
  else
  {
    firstRomDisplay=ucFicAct;
    romSelected=0;
  }
  dsDisplayFiles(firstRomDisplay,romSelected);
  while (!bDone)
  {
    if (keysCurrent() & KEY_UP)
    {
      if (!ucHaut)
      {
        ucFicAct = (ucFicAct>0 ? ucFicAct-1 : countvcs-1);
        if (romSelected>uNbRSPage) { romSelected -= 1; }
        else {
          if (firstRomDisplay>0) { firstRomDisplay -= 1; }
          else {
            if (romSelected>0) { romSelected -= 1; }
            else {
              firstRomDisplay=countvcs-nbRomPerPage;
              romSelected=nbRomPerPage-1;
            }
          }
        }
        ucHaut=0x01;
        dsDisplayFiles(firstRomDisplay,romSelected);
      }
      else {

        ucHaut++;
        if (ucHaut>10) ucHaut=0;
      }
      uLenFic=0; ucFlip=0; ucFlop=0;
    }
    else
    {
      ucHaut = 0;
    }
    if (keysCurrent() & KEY_DOWN)
    {
      if (!ucBas) {
        ucFicAct = (ucFicAct< countvcs-1 ? ucFicAct+1 : 0);
        if (romSelected<uNbRSPage-1) { romSelected += 1; }
        else {
          if (firstRomDisplay<countvcs-nbRomPerPage) { firstRomDisplay += 1; }
          else {
            if (romSelected<nbRomPerPage-1) { romSelected += 1; }
            else {
              firstRomDisplay=0;
              romSelected=0;
            }
          }
        }
        ucBas=0x01;
        dsDisplayFiles(firstRomDisplay,romSelected);
      }
      else
      {
        ucBas++;
        if (ucBas>10) ucBas=0;
      }
      uLenFic=0; ucFlip=0; ucFlop=0;
    }
    else {
      ucBas = 0;
    }
    if ((keysCurrent() & KEY_R) || (keysCurrent() & KEY_RIGHT))
    {
      if (!ucSBas)
      {
        ucFicAct = (ucFicAct< countvcs-nbRomPerPage ? ucFicAct+nbRomPerPage : countvcs-nbRomPerPage);
        if (firstRomDisplay<countvcs-nbRomPerPage) { firstRomDisplay += nbRomPerPage; }
        else { firstRomDisplay = countvcs-nbRomPerPage; }
        if (ucFicAct == countvcs-nbRomPerPage) romSelected = 0;
        ucSBas=0x01;
        dsDisplayFiles(firstRomDisplay,romSelected);
      }
      else
      {
        ucSBas++;
        if (ucSBas>10) ucSBas=0;
      }
      uLenFic=0; ucFlip=0; ucFlop=0;
    }
    else {
      ucSBas = 0;
    }
    if ((keysCurrent() & KEY_L) || (keysCurrent() & KEY_LEFT))
    {
      if (!ucSHaut)
      {
        ucFicAct = (ucFicAct> nbRomPerPage ? ucFicAct-nbRomPerPage : 0);
        if (firstRomDisplay>nbRomPerPage) { firstRomDisplay -= nbRomPerPage; }
        else { firstRomDisplay = 0; }
        if (ucFicAct == 0) romSelected = 0;
        if (romSelected > ucFicAct) romSelected = ucFicAct;
        ucSHaut=0x01;
        dsDisplayFiles(firstRomDisplay,romSelected);
      }
      else
      {
        ucSHaut++;
        if (ucSHaut>10) ucSHaut=0;
      }
      uLenFic=0; ucFlip=0; ucFlop=0;
    }
    else {
      ucSHaut = 0;
    }

    // The SELECT key will toggle favorites
    if (keysCurrent() & KEY_SELECT)
    {
        if (!vcsromlist[ucFicAct].directory)
        {
            ToggleFavorite(vcsromlist[ucFicAct].filename);
            dsDisplayFiles(firstRomDisplay,romSelected);
            SaveFavorites();
            while (keysCurrent() & KEY_SELECT)
            {
                WAITVBL;
            }
        }
    }

    if ( keysCurrent() & KEY_B )
    {
      bDone=true;
      while (keysCurrent() & KEY_B);
    }

    if (keysCurrent() & KEY_A || keysCurrent() & KEY_Y)
    {
      if (!vcsromlist[ucFicAct].directory)
      {
        bRet=true;
        bDone=true;
        bHaltEmulation = 0;
        if (keysCurrent() & KEY_Y)
        {
           bHaltEmulation = 1;
        }
        else
        {
            tv_type_requested = NTSC;
            myCartInfo.tv_type = NTSC;
        }

        if (keysCurrent() & KEY_X)
        {
            DEBUG_DUMP = 1;
        }
        else
        {
            DEBUG_DUMP = 0;
        }
      }
      else
      {
        chdir(vcsromlist[ucFicAct].filename);
        vcsFindFiles();
        ucFicAct = 0;
        nbRomPerPage = (countvcs>=16 ? 16 : countvcs);
        uNbRSPage = (countvcs>=5 ? 5 : countvcs);
        if (ucFicAct>countvcs-nbRomPerPage) {
          firstRomDisplay=countvcs-nbRomPerPage;
          romSelected=ucFicAct-countvcs+nbRomPerPage;
        }
        else {
          firstRomDisplay=ucFicAct;
          romSelected=0;
        }
        dsDisplayFiles(firstRomDisplay,romSelected);
        while (keysCurrent() & KEY_A);
      }
    }

    // If the filename is too long... scroll it.
    if (strlen(vcsromlist[ucFicAct].filename) > 29)
    {
      ucFlip++;
      if (ucFlip >= 15)
      {
        ucFlip = 0;
        uLenFic++;
        if ((uLenFic+29)>(u16)strlen(vcsromlist[ucFicAct].filename))
        {
          ucFlop++;
          if (ucFlop >= 15)
          {
            uLenFic=0;
            ucFlop = 0;
          }
          else
            uLenFic--;
        }
        strncpy(szName,vcsromlist[ucFicAct].filename+uLenFic,29);
        szName[29] = '\0';
        dsPrintValue(1,5+romSelected,1,szName);
      }
    }

    swiWaitForVBlank();
  }

  dsShowScreenMain(false);

  return bRet;
}

unsigned int dsWaitOnMenu(unsigned int actState)
{
  unsigned short int uState=STELLADS_PLAYINIT;
  unsigned short int keys_pressed;
  u8 bDone=false, romSel;
  short int iTx,iTy;

  while (!bDone)
  {
    // wait for stylus
    keys_pressed = keysCurrent();
    if (keys_pressed & KEY_TOUCH) {
      touchPosition touch;
      touchRead(&touch);
      iTx = touch.px;
      iTy = touch.py;
      if ((iTx>10) && (iTx<40) && (iTy>26) && (iTy<65)) { // 24,36  -> 38,64   quit
        dsDisplayButton(1);
        bDone=dsWaitOnQuit();
        if (bDone) uState=STELLADS_QUITSTDS;
      }
      if ((iTx>47) && (iTx<209) && (iTy>99) && (iTy<133)) {     // 48,100 -> 208,132 cartridge slot
        bDone=true;
        // Find files in current directory and show it
        vcsFindFiles();
        romSel=dsWaitForRom();
        if (romSel)
        {
          uState=STELLADS_PLAYINIT;
          bDone = dsLoadGame(vcsromlist[ucFicAct].filename);
        }
        else { uState=actState; }
      }
    }
    swiWaitForVBlank();
  }

  return uState;
}

ITCM_CODE void dsPrintValue(int x, int y, unsigned int isSelect, char *pchStr)
{
  static u16 *ptrScreen,*ptrMap;
  u16 usCharac;
  char *pTrTxt=pchStr;
  char ch;

  ptrScreen=(u16*) (bgGetMapPtr(bg1b))+x+(y<<5);
  ptrMap=(u16*) (bgGetMapPtr(bg0b)+(2*isSelect+24)*32);

  while((*pTrTxt)!='\0' )
  {
    ch = *pTrTxt;
    if (ch >= 'a' && ch <= 'z') ch -= 32; // Faster than strcpy/strtoupper
    if ((ch) == '|')
      usCharac=*(ptrMap);
    else if (((ch)<' ') || ((ch)>'_'))
      usCharac=*(ptrMap);
    else if((ch)<'@')
      usCharac=*(ptrMap+(ch)-' ');
    else
      usCharac=*(ptrMap+32+(ch)-'@');
    *ptrScreen++=usCharac;
    pTrTxt++;
  }
}

#if ATARIVOX_PROFILE
static void dsPrintROMBytes(int row, const char* label, const uInt8* bytes, unsigned length)
{
    static const char hex[] = "0123456789ABCDEF";
    char line[33];
    memset(line, ' ', 32);
    line[32] = 0;
    memcpy(line, label, strlen(label));
    for (unsigned i = 0; i < length && i < 8; ++i)
    {
        line[5 + i * 3] = hex[bytes[i] >> 4];
        line[6 + i * 3] = hex[bytes[i] & 15];
    }
    dsPrintValue(0,row,0,line);
}
#endif

__attribute__((noinline)) void dsPrintFPS(void)
{
  char fpsbuf[4];
  if ((!full_speed) && (gAtariFrames>60)) gAtariFrames--;
  fpsbuf[0] = '0' + (gAtariFrames/100);
  fpsbuf[1] = '0' + (gAtariFrames%100)/10;
  fpsbuf[2] = '0' + (gAtariFrames%10);
  fpsbuf[3] = 0;
  gAtariFrames=0;

  u16 *ptrScreen,*ptrMap;
  char *pTrTxt=fpsbuf;

  ptrScreen=(u16*) (bgGetMapPtr(bg1b))+0+(0<<5);
  ptrMap=(u16*) (bgGetMapPtr(bg0b)+(2*0+24)*32);

  while((*pTrTxt)!='\0')
  {
    *ptrScreen++ = *(ptrMap+(*pTrTxt++)-' ');
  }
#if ATARIVOX_PROFILE
  if (gAtariVox)
  {
    const AtariVox::AudioStats stats = gAtariVox->audioStats();
    char audio[29];
    snprintf(audio, sizeof(audio), "E%3u%% S%3u%% P%3u%% U%03u",
        avoxCpu.emulation, avoxCpu.speech, avoxCpu.plumbing,
        stats.underruns < 1000 ? stats.underruns : 999);
    dsPrintValue(4,0,0,audio);
    if (gAtariVox->hasROMSpeech())
    {
      const AtariVox::ROMStats rom = gAtariVox->takeROMStats();
      const uint64_t total = static_cast<uint64_t>(rom.synthesis.cached) + rom.synthesis.full;
      char line[33];
      snprintf(line, sizeof(line), "B%u C%3u%% F%3u%% N%3u%% M%03u",
          rom.synthesis.attached ? 1 : 0,
          total ? static_cast<unsigned>(rom.synthesis.cached * 100ULL / total) : 0,
          total ? static_cast<unsigned>(rom.synthesis.full * 100ULL / total) : 0,
          total ? static_cast<unsigned>(rom.synthesis.no_prefix * 100ULL / total) : 0,
          rom.synthesis.misses < 1000 ? rom.synthesis.misses : 999);
      dsPrintValue(0,1,0,line);
      dsPrintROMBytes(2, "IN", rom.recent, rom.recentLength);
      dsPrintROMBytes(3, "MISS", rom.synthesis.prefix, rom.synthesis.prefix_length);
    }
  }
#endif
}


//---------------------------------------------------------------------------------
bool dsInstallSoundEmuFIFO(void)
{
    if (isDSiMode())
    {
        aptr = (uint16*)((uint32)&sound_buffer[0] + 0xA000000);
        bptr = (uint16*)((uint32)&sound_buffer[2] + 0xA000000);
    }
    else
    {
        aptr = (uint16*)((uint32)&sound_buffer[0] + 0x00400000);
        bptr = (uint16*)((uint32)&sound_buffer[2] + 0x00400000);
    }

    FifoMessage msg;
    msg.SoundPlay.data = &sound_buffer;
    msg.SoundPlay.freq = EMU_SOUND_FREQUENCY;
    msg.SoundPlay.volume = 127;
    msg.SoundPlay.pan = 64;
    msg.SoundPlay.loop = 1;
    msg.SoundPlay.format = (EMU_SOUND_CHANNEL << 4) | SoundFormat_16Bit;
    msg.SoundPlay.loopPoint = 0;
    msg.SoundPlay.dataSize = 4 >> 2;
    msg.type = EMUARM7_PLAY_SND;
    const bool sent = fifoSendDatamsg(FIFO_USER_01, sizeof(msg), (u8*)&msg);
    if (!sent)
        fprintf(stderr, "Audio: unable to configure ARM7 playback\n");
    return sent;
}

__attribute__((noinline)) void ProcessAtariKeypad(void)
{
    touchPosition touch;
    touchRead(&touch);

    if (myCartInfo.controllerType == CTR_KEYBOARD0)
    {
        if (touch.px > 60  && touch.px < 105 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardZero1,     1);
        if (touch.px >105  && touch.px < 150 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardZero2,     1);
        if (touch.px >151  && touch.px < 195 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardZero3,     1);

        if (touch.px > 60  && touch.px < 105 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardZero4,   1);
        if (touch.px >105  && touch.px < 150 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardZero5,   1);
        if (touch.px >151  && touch.px < 195 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardZero6,   1);

        if (touch.px > 60  && touch.px < 105 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardZero7,  1);
        if (touch.px >105  && touch.px < 150 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardZero8,  1);
        if (touch.px >151  && touch.px < 195 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardZero9,  1);

        if (touch.px > 60  && touch.px < 105 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardZeroStar,  1);
        if (touch.px >105  && touch.px < 150 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardZero0,     1);
        if (touch.px >151  && touch.px < 195 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardZeroPound, 1);
    }
    else
    {
        // Keyboard 0
        if (touch.px > 10  && touch.px < 45  && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardZero1,     1);
        if (touch.px >=45  && touch.px < 81  && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardZero2,     1);
        if (touch.px >=81  && touch.px < 120 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardZero3,     1);

        if (touch.px > 10  && touch.px < 45  && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardZero4,   1);
        if (touch.px >=45  && touch.px < 81  && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardZero5,   1);
        if (touch.px >=81  && touch.px < 120 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardZero6,   1);

        if (touch.px > 10  && touch.px < 45  && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardZero7,  1);
        if (touch.px >=45  && touch.px < 81  && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardZero8,  1);
        if (touch.px >=81  && touch.px < 120 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardZero9,  1);

        if (touch.px > 10  && touch.px < 45  && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardZeroStar,  1);
        if (touch.px >=45  && touch.px < 81  && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardZero0,     1);
        if (touch.px >=81  && touch.px < 120 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardZeroPound, 1);

        // Keyboard 1
        if (touch.px >138  && touch.px < 174 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardOne1,     1);
        if (touch.px >=174 && touch.px < 211 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardOne2,     1);
        if (touch.px >=211 && touch.px < 249 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardOne3,     1);

        if (touch.px >138  && touch.px < 174 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardOne4,   1);
        if (touch.px >=174 && touch.px < 211 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardOne5,   1);
        if (touch.px >=211 && touch.px < 249 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardOne6,   1);

        if (touch.px >138  && touch.px < 174 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardOne7,  1);
        if (touch.px >=174 && touch.px < 211 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardOne8,  1);
        if (touch.px >=211 && touch.px < 249 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardOne9,  1);

        if (touch.px >138  && touch.px < 174 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardOneStar,  1);
        if (touch.px >=174 && touch.px < 211 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardOne0,     1);
        if (touch.px >=211 && touch.px < 249 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardOnePound, 1);
    }
}

__attribute__((noinline)) void ClearAtariKeypad(void)
{
    myStellaEvent.set(Event::KeyboardZero1,     0);
    myStellaEvent.set(Event::KeyboardZero2,     0);
    myStellaEvent.set(Event::KeyboardZero3,     0);
    myStellaEvent.set(Event::KeyboardZero4,     0);
    myStellaEvent.set(Event::KeyboardZero5,     0);
    myStellaEvent.set(Event::KeyboardZero6,     0);
    myStellaEvent.set(Event::KeyboardZero7,     0);
    myStellaEvent.set(Event::KeyboardZero8,     0);
    myStellaEvent.set(Event::KeyboardZero9,     0);
    myStellaEvent.set(Event::KeyboardZeroStar,  0);
    myStellaEvent.set(Event::KeyboardZero0,     0);
    myStellaEvent.set(Event::KeyboardZeroPound, 0);

    myStellaEvent.set(Event::KeyboardOne1,     0);
    myStellaEvent.set(Event::KeyboardOne2,     0);
    myStellaEvent.set(Event::KeyboardOne3,     0);
    myStellaEvent.set(Event::KeyboardOne4,     0);
    myStellaEvent.set(Event::KeyboardOne5,     0);
    myStellaEvent.set(Event::KeyboardOne6,     0);
    myStellaEvent.set(Event::KeyboardOne7,     0);
    myStellaEvent.set(Event::KeyboardOne8,     0);
    myStellaEvent.set(Event::KeyboardOne9,     0);
    myStellaEvent.set(Event::KeyboardOneStar,  0);
    myStellaEvent.set(Event::KeyboardOne0,     0);
    myStellaEvent.set(Event::KeyboardOnePound, 0);
}

__attribute__((noinline)) void CheckSpecialKeypadHandling(unsigned short keys_pressed)
{
    // Allow directional arrows instead of keypad for convenience - most of the "edutainment"
    // games use the kids controller but really for nothing more than direction/fire.
    if ((myCartInfo.special == SPEC_ALPHABM) || (myCartInfo.special == SPEC_COOKIEM))
    {
        if (keys_pressed & (KEY_UP))    myStellaEvent.set(Event::KeyboardZero2,     1);
        if (keys_pressed & (KEY_DOWN))  myStellaEvent.set(Event::KeyboardZero8,     1);
        if (keys_pressed & (KEY_LEFT))  myStellaEvent.set(Event::KeyboardZero4,     1);
        if (keys_pressed & (KEY_RIGHT)) myStellaEvent.set(Event::KeyboardZero6,     1);
        if (keys_pressed & (KEY_A | KEY_B)) myStellaEvent.set(Event::KeyboardZero5, 1);
    }
    else if (myCartInfo.special == SPEC_OSCAR)
    {
        if (keys_pressed & (KEY_UP))    myStellaEvent.set(Event::KeyboardZero5,     1);
        if (keys_pressed & (KEY_DOWN))  myStellaEvent.set(Event::KeyboardZero0,     1);
        if (keys_pressed & (KEY_LEFT))  myStellaEvent.set(Event::KeyboardZero7,     1);
        if (keys_pressed & (KEY_RIGHT)) myStellaEvent.set(Event::KeyboardZero9,     1);
        if (keys_pressed & (KEY_Y))     myStellaEvent.set(Event::KeyboardZero1,     1);
        if (keys_pressed & (KEY_X))     myStellaEvent.set(Event::KeyboardZero2,     1);
        if (keys_pressed & (KEY_A))     myStellaEvent.set(Event::KeyboardZero3,     1);
        if (keys_pressed & (KEY_B))     myStellaEvent.set(Event::KeyboardZero8,     1);
    }
    else if (myCartInfo.special == SPEC_BIGBIRD)
    {
        if (keys_pressed & (KEY_LEFT))  myStellaEvent.set(Event::KeyboardZero5,     1);
        if (keys_pressed & (KEY_RIGHT)) myStellaEvent.set(Event::KeyboardZero6,     1);
    }
}

short int iTx,iTy;
static u16 dampen=0;
static u16 info_dampen=0;
static u16 driving_dampen = 0;
static uInt8 bSelectOrResetWasPressed = 0;

ITCM_CODE void dsMainLoop(void)
{
    uInt16 keys_pressed;
    uInt8 rapid_fire   = 0;
    uInt8 button_fire  = false;
    uInt8 button_up    = false;
    uInt8 button_down  = false;
    uInt8 button_left  = false;
    uInt8 button_right = false;
    uInt8 temp_full_speed = 0;

    last_keys_pressed = -1;
    full_speed = 0;
    fpsDisplay = 0;
    bSelectOrResetWasPressed = 0;

    // Timers are fed with 33.513982 MHz clock.
    // With DIV_1024 the clock is 32,728.5 ticks per sec...
    TIMER0_DATA=0;
    TIMER0_CR=TIMER_ENABLE|TIMER_DIV_1024;
    TIMER1_DATA=0;
    TIMER1_CR=TIMER_ENABLE | TIMER_DIV_1024;

    while(emuState != STELLADS_QUITSTDS)
    {
        switch (emuState)
        {
        case STELLADS_MENUINIT:
            dsShowScreenMain(true);
            emuState = STELLADS_MENUSHOW;
            break;

        case STELLADS_MENUSHOW:
            emuState = dsWaitOnMenu(STELLADS_MENUSHOW);
            break;

        case STELLADS_PLAYINIT:
            dsShowScreenEmu();
            emuState = STELLADS_PLAYGAME;
            dampen=0; // Process things like holding RESET at power-up immediately
            ds_vblank_count = 0;
            atari_frames = 0;
            TIMER0_DATA=0;
            break;

        case STELLADS_PLAYGAME:
            // ------------------------------------------------------------------------------------
            // If we get above 50K, that means we've fallen way behind - so just unthrottle until
            // the next 50/60 frame mark. If we don't do this and we do wrap the timer at at 64K,
            // we will end up with a pause/gap in play as we catch back up to the frame counter.
            // ------------------------------------------------------------------------------------
            if (TIMER0_DATA > 50000)
            {
                temp_full_speed = 1;
            }

            // -----------------------------------------------------------------------------
            // Use the DS VCount interrupt to time the frames to help reduce visual tearing.
            // -----------------------------------------------------------------------------
            if ((full_speed || temp_full_speed) == 0)
            {
                if (myCartInfo.tv_type) // For PAL, we use the TIMER
                {
                    while (TIMER0_DATA < 655*atari_frames)
                        ;
                }
                else // For NTSC, we do a 'true-sync' to the DS VBlank
                {
                    while (ds_vblank_count < atari_frames)
                        ;
                }
            }

            // Have we processed 50/60 frames... start over...
            if (++atari_frames == (myCartInfo.tv_type ? 50:60))
            {
                TIMER0_CR=0;
                TIMER0_DATA=0;
                TIMER0_CR=TIMER_ENABLE|TIMER_DIV_1024;
                atari_frames=0;
                ds_vblank_count = 0;
                temp_full_speed = 0;
            }

            // Wait for keys
            scanKeys();
            keys_pressed = keysCurrent();

            switch (myCartInfo.controllerType)
            {
                case CTR_LJOY:
                case CTR_ATARIVOX:
                case CTR_RJOY:
                    button_fire  = false;
                    button_up    = false;
                    button_down  = false;
                    button_left  = false;
                    button_right = false;

                    if (keys_pressed & (KEY_A))
                    {
                        if ((myCartInfo.aButton == BUTTON_FIRE))           button_fire  = true;
                        else if ((myCartInfo.aButton == BUTTON_JOY_UP))    button_up    = true;
                        else if ((myCartInfo.aButton == BUTTON_JOY_DOWN))  button_down  = true;
                        else if ((myCartInfo.aButton == BUTTON_JOY_LEFT))  button_left  = true;
                        else if ((myCartInfo.aButton == BUTTON_JOY_RIGHT)) button_right = true;
                        else if ((myCartInfo.aButton == BUTTON_AUTOFIRE))  button_fire  = (++rapid_fire & 0x08);
                        else if ((myCartInfo.aButton == BUTTON_SHIFT_UP))  {temp_shift = -16; shiftTime=0;}
                        else if ((myCartInfo.aButton == BUTTON_SHIFT_DN))  {temp_shift = +16; shiftTime=0;}
                    }
                    if (keys_pressed & (KEY_B))
                    {
                        if ((myCartInfo.bButton == BUTTON_FIRE))           button_fire  = true;
                        else if ((myCartInfo.bButton == BUTTON_JOY_UP))    button_up    = true;
                        else if ((myCartInfo.bButton == BUTTON_JOY_DOWN))  button_down  = true;
                        else if ((myCartInfo.bButton == BUTTON_JOY_LEFT))  button_left  = true;
                        else if ((myCartInfo.bButton == BUTTON_JOY_RIGHT)) button_right = true;
                        else if ((myCartInfo.bButton == BUTTON_AUTOFIRE))  button_fire  = (++rapid_fire & 0x08);
                        else if ((myCartInfo.bButton == BUTTON_SHIFT_UP))  {temp_shift = -16; shiftTime=0;}
                        else if ((myCartInfo.bButton == BUTTON_SHIFT_DN))  {temp_shift = +16; shiftTime=0;}
                    }
                    if (keys_pressed & (KEY_X))
                    {
                        if ((myCartInfo.xButton == BUTTON_FIRE))           button_fire  = true;
                        else if ((myCartInfo.xButton == BUTTON_JOY_UP))    button_up    = true;
                        else if ((myCartInfo.xButton == BUTTON_JOY_DOWN))  button_down  = true;
                        else if ((myCartInfo.xButton == BUTTON_JOY_LEFT))  button_left  = true;
                        else if ((myCartInfo.xButton == BUTTON_JOY_RIGHT)) button_right = true;
                        else if ((myCartInfo.xButton == BUTTON_AUTOFIRE))  button_fire  = (++rapid_fire & 0x08);
                        else if ((myCartInfo.xButton == BUTTON_SHIFT_UP))  {temp_shift = -16; shiftTime=0;}
                        else if ((myCartInfo.xButton == BUTTON_SHIFT_DN))  {temp_shift = +16; shiftTime=0;}
                    }
                    if (keys_pressed & (KEY_Y))
                    {
                        if ((myCartInfo.yButton == BUTTON_FIRE))           button_fire  = true;
                        else if ((myCartInfo.yButton == BUTTON_JOY_UP))    button_up    = true;
                        else if ((myCartInfo.yButton == BUTTON_JOY_DOWN))  button_down  = true;
                        else if ((myCartInfo.yButton == BUTTON_JOY_LEFT))  button_left  = true;
                        else if ((myCartInfo.yButton == BUTTON_JOY_RIGHT)) button_right = true;
                        else if ((myCartInfo.yButton == BUTTON_AUTOFIRE))  button_fire  = (++rapid_fire & 0x08);
                        else if ((myCartInfo.yButton == BUTTON_SHIFT_UP))  {temp_shift = -16; shiftTime=0;}
                        else if ((myCartInfo.yButton == BUTTON_SHIFT_DN))  {temp_shift = +16; shiftTime=0;}
                    }

                    if (keys_pressed & (KEY_UP))                      button_up    = true;
                    else if (keys_pressed & (KEY_DOWN))               button_down  = true;
                    if (keys_pressed & (KEY_LEFT))                    button_left  = true;
                    else if (keys_pressed & (KEY_RIGHT))              button_right = true;

                    if (myCartInfo.controllerType != CTR_RJOY)
                    {
                        myStellaEvent.set(Event::JoystickZeroFire,  button_fire);
                        myStellaEvent.set(Event::JoystickZeroUp,    button_up);
                        myStellaEvent.set(Event::JoystickZeroDown,  button_down);
                        myStellaEvent.set(Event::JoystickZeroLeft,  button_left);
                        myStellaEvent.set(Event::JoystickZeroRight, button_right);
                    }
                    else // RIGHT JOY
                    {
                        myStellaEvent.set(Event::JoystickOneFire,  button_fire);
                        myStellaEvent.set(Event::JoystickOneUp,    button_up);
                        myStellaEvent.set(Event::JoystickOneDown,  button_down);
                        myStellaEvent.set(Event::JoystickOneLeft,  button_left);
                        myStellaEvent.set(Event::JoystickOneRight, button_right);
                    }
                    break;

                case CTR_MCA:
                    myStellaEvent.set(Event::JoystickOneLeft,       (keys_pressed & (KEY_Y)));
                    myStellaEvent.set(Event::JoystickOneDown,       (keys_pressed & (KEY_B)));
                    myStellaEvent.set(Event::JoystickOneRight,      (keys_pressed & (KEY_A)));

                    myStellaEvent.set(Event::JoystickZeroUp,        keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,      keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_RIGHT));
                    break;

                case CTR_STARGATE:
                    myStellaEvent.set(Event::JoystickZeroUp,        keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,      keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_RIGHT));
                    myStellaEvent.set(Event::JoystickZeroFire,      keys_pressed & (KEY_A));

                    myStellaEvent.set(Event::JoystickOneUp,         keys_pressed & (KEY_X));
                    myStellaEvent.set(Event::JoystickOneDown,       keys_pressed & (KEY_Y));
                    myStellaEvent.set(Event::JoystickOneFire,       keys_pressed & (KEY_B));

                    break;

                case CTR_SOLARIS:
                    myStellaEvent.set(Event::JoystickZeroUp,        keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,      keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_RIGHT));
                    myStellaEvent.set(Event::JoystickZeroFire,      ((keys_pressed & (KEY_A)) | (keys_pressed & (KEY_B))));
                    myStellaEvent.set(Event::JoystickOneFire,       ((keys_pressed & (KEY_X)) | (keys_pressed & (KEY_Y))));
                    break;

                case CTR_RAIDERS:
                    myStellaEvent.set(Event::JoystickOneUp,         keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickOneDown,       keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickOneLeft,       keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickOneRight,      keys_pressed & (KEY_RIGHT));
                    myStellaEvent.set(Event::JoystickOneFire,       keys_pressed & (KEY_A));

                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_X));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_Y));
                    myStellaEvent.set(Event::JoystickZeroFire,      keys_pressed & (KEY_B));
                    break;

                case CTR_TWINSTICK:
                    myStellaEvent.set(Event::JoystickZeroUp,        keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,      keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_RIGHT));

                    myStellaEvent.set(Event::JoystickOneUp,         keys_pressed & (KEY_X));
                    myStellaEvent.set(Event::JoystickOneDown,       keys_pressed & (KEY_B));
                    myStellaEvent.set(Event::JoystickOneLeft,       keys_pressed & (KEY_Y));
                    myStellaEvent.set(Event::JoystickOneRight,      keys_pressed & (KEY_A));

                    myStellaEvent.set(Event::JoystickZeroFire,      keys_pressed & (KEY_L));
                    myStellaEvent.set(Event::JoystickOneFire,       keys_pressed & (KEY_R));
                    break;

                case CTR_QUADTARI:
                    myStellaEvent.set(Event::JoystickZeroUp,        keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,      keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_RIGHT));

                    myStellaEvent.set(Event::JoystickOneUp,         keys_pressed & (KEY_X));
                    myStellaEvent.set(Event::JoystickOneDown,       keys_pressed & (KEY_B));
                    myStellaEvent.set(Event::JoystickOneLeft,       keys_pressed & (KEY_Y));
                    myStellaEvent.set(Event::JoystickOneRight,      keys_pressed & (KEY_A));

                    myStellaEvent.set(Event::JoystickZeroFire,      keys_pressed & (KEY_L));
                    myStellaEvent.set(Event::JoystickOneFire,       keys_pressed & (KEY_R));
                    break;

                case CTR_BOOSTER:
                    myStellaEvent.set(Event::JoystickZeroUp,         keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,       keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,       keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,      keys_pressed & (KEY_RIGHT));
                    myStellaEvent.set(Event::BoosterGripZeroTrigger, keys_pressed & (KEY_A));
                    myStellaEvent.set(Event::BoosterGripZeroBooster, keys_pressed & (KEY_B));
                    break;

                case CTR_GENESIS:
                    myStellaEvent.set(Event::JoystickZeroFire,      (keys_pressed & (KEY_A)) | (keys_pressed & (KEY_Y))); // Normal fire button
                    myStellaEvent.set(Event::BoosterGripZeroBooster,(keys_pressed & (KEY_B)));    // Second Genesis button "C" is mapped here
                    myStellaEvent.set(Event::JoystickZeroUp,        keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,      keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,      keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,     keys_pressed & (KEY_RIGHT));

                    if (keys_pressed & (KEY_X))
                    {
                             if ((myCartInfo.xButton == BUTTON_SHIFT_UP))  {temp_shift = -16; shiftTime=0;}
                        else if ((myCartInfo.xButton == BUTTON_SHIFT_DN))  {temp_shift = +16; shiftTime=0;}
                    }
                    break;

                case CTR_STARRAID:
                    myStellaEvent.set(Event::JoystickZeroUp,         keys_pressed & (KEY_UP));
                    myStellaEvent.set(Event::JoystickZeroDown,       keys_pressed & (KEY_DOWN));
                    myStellaEvent.set(Event::JoystickZeroLeft,       keys_pressed & (KEY_LEFT));
                    myStellaEvent.set(Event::JoystickZeroRight,      keys_pressed & (KEY_RIGHT));
                    myStellaEvent.set(Event::JoystickZeroFire,       ((keys_pressed & (KEY_A)) | (keys_pressed & (KEY_B))));

                    if (bShowKeyboard  && (keys_pressed & KEY_TOUCH))
                    {
                        touchPosition touch;
                        touchRead(&touch);
                        keys_touch = 1;

                        if (touch.px > 60  && touch.px < 105 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardOne1,     1);
                        if (touch.px >105  && touch.px < 150 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardOne2,     1);
                        if (touch.px >151  && touch.px < 195 && touch.py > 5 && touch.py < 50) myStellaEvent.set(Event::KeyboardOne3,     1);

                        if (touch.px > 60  && touch.px < 105 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardOne4,   1);
                        if (touch.px >105  && touch.px < 150 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardOne5,   1);
                        if (touch.px >151  && touch.px < 195 && touch.py > 55 && touch.py < 100) myStellaEvent.set(Event::KeyboardOne6,   1);

                        if (touch.px > 60  && touch.px < 105 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardOne7,  1);
                        if (touch.px >105  && touch.px < 150 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardOne8,  1);
                        if (touch.px >151  && touch.px < 195 && touch.py > 105 && touch.py < 150) myStellaEvent.set(Event::KeyboardOne9,  1);

                        if (touch.px > 60  && touch.px < 105 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardOneStar,  1);
                        if (touch.px >105  && touch.px < 150 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardOne0,     1);
                        if (touch.px >151  && touch.px < 195 && touch.py > 150 && touch.py < 200) myStellaEvent.set(Event::KeyboardOnePound, 1);
                    }
                    else
                    {
                        myStellaEvent.set(Event::KeyboardOne1,     0);
                        myStellaEvent.set(Event::KeyboardOne2,     0);
                        myStellaEvent.set(Event::KeyboardOne3,     0);
                        myStellaEvent.set(Event::KeyboardOne4,     0);
                        myStellaEvent.set(Event::KeyboardOne5,     0);
                        myStellaEvent.set(Event::KeyboardOne6,     0);
                        myStellaEvent.set(Event::KeyboardOne7,     0);
                        myStellaEvent.set(Event::KeyboardOne8,     0);
                        myStellaEvent.set(Event::KeyboardOne9,     0);
                        myStellaEvent.set(Event::KeyboardOneStar,  0);
                        myStellaEvent.set(Event::KeyboardOne0,     0);
                        myStellaEvent.set(Event::KeyboardOnePound, 0);
                    }
                    break;

                case CTR_BUMPBASH:
                    myStellaEvent.set(Event::PaddleZeroFire,     (keys_pressed & (KEY_B | KEY_Y | KEY_L)));
                    myStellaEvent.set(Event::PaddleOneFire,      (keys_pressed & (KEY_A | KEY_X | KEY_R)));
                    break;

                case CTR_PADDLE0:
                case CTR_PADDLE1:
                    if(keys_pressed & (KEY_LEFT))
                    {
                        uInt8 sens = myCartInfo.analogSensitivity;
                        if (keys_pressed & KEY_X) sens += 4;
                        if (keys_pressed & KEY_Y) sens -= 4;
                        theConsole->fakePaddleResistance += (10000 * sens) / 10;
                        if (theConsole->fakePaddleResistance > MAX_RESISTANCE) theConsole->fakePaddleResistance = MAX_RESISTANCE;
                        myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE0 ?  Event::PaddleZeroResistance : Event::PaddleOneResistance, theConsole->fakePaddleResistance);
                    }
                    else
                    if(keys_pressed & (KEY_RIGHT))
                    {
                        uInt8 sens = myCartInfo.analogSensitivity;
                        if (keys_pressed & KEY_X) sens += 4;
                        if (keys_pressed & KEY_Y) sens -= 4;
                        theConsole->fakePaddleResistance -= (10000 * sens) / 10;
                        if (theConsole->fakePaddleResistance < MIN_RESISTANCE) theConsole->fakePaddleResistance = MIN_RESISTANCE;
                        myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE0 ?  Event::PaddleZeroResistance : Event::PaddleOneResistance, theConsole->fakePaddleResistance);
                    }
                    else
                    if (bShowPaddles  && (keys_pressed & KEY_TOUCH))
                    {
                        touchPosition touch;
                        touchRead(&touch);
                        theConsole->fakePaddleResistance = ((MIN_RESISTANCE+MAX_RESISTANCE) - ((MAX_RESISTANCE / 255) * touch.px));
                        keys_touch = 1;
                        myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE0 ?  Event::PaddleZeroResistance : Event::PaddleOneResistance, theConsole->fakePaddleResistance);
                    }

                    myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE0 ?  Event::PaddleZeroFire : Event::PaddleOneFire, (keys_pressed & (KEY_A | KEY_B | KEY_R | KEY_L)));  // Any of these trigger it
                    if (keys_pressed & (KEY_L | KEY_R))
                    {
                        keys_pressed = 0;   // If these were pressed... don't handle them below...
                    }
                    break;

                case CTR_PADDLE2:
                case CTR_PADDLE3:
                    if(keys_pressed & (KEY_LEFT))
                    {
                        theConsole->fakePaddleResistance += (10000 * myCartInfo.analogSensitivity) / 10;
                        if (theConsole->fakePaddleResistance > MAX_RESISTANCE) theConsole->fakePaddleResistance = MAX_RESISTANCE;
                        myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE2 ?  Event::PaddleTwoResistance : Event::PaddleThreeResistance, theConsole->fakePaddleResistance);
                    }
                    else
                    if(keys_pressed & (KEY_RIGHT))
                    {
                        theConsole->fakePaddleResistance -= (10000 * myCartInfo.analogSensitivity) / 10;
                        if (theConsole->fakePaddleResistance < MIN_RESISTANCE) theConsole->fakePaddleResistance = MIN_RESISTANCE;
                        myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE2 ?  Event::PaddleTwoResistance : Event::PaddleThreeResistance, theConsole->fakePaddleResistance);
                    }
                    else
                    if (bShowPaddles  && (keys_pressed & KEY_TOUCH))
                    {
                        touchPosition touch;
                        touchRead(&touch);
                        theConsole->fakePaddleResistance = ((MIN_RESISTANCE+MAX_RESISTANCE) - ((MAX_RESISTANCE / 255) * touch.px));
                        keys_touch = 1;
                        myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE2 ?  Event::PaddleTwoResistance : Event::PaddleThreeResistance, theConsole->fakePaddleResistance);
                    }

                    myStellaEvent.set(myCartInfo.controllerType == CTR_PADDLE2 ?  Event::PaddleTwoFire : Event::PaddleThreeFire, (keys_pressed & (KEY_A | KEY_B | KEY_R | KEY_L)));  // Any of these trigger it
                    if (keys_pressed & (KEY_L | KEY_R))
                    {
                        keys_pressed = 0;   // If these were pressed... don't handle them below...
                    }
                    break;

                case CTR_DRIVING:
                    if (++driving_dampen % 2)
                    {
                        myStellaEvent.set(Event::DrivingZeroCounterClockwise, keys_pressed & (KEY_LEFT));
                        myStellaEvent.set(Event::DrivingZeroClockwise, keys_pressed & (KEY_RIGHT));
                        myStellaEvent.set(Event::DrivingZeroFire, (keys_pressed & (KEY_A)) || (keys_pressed & (KEY_B)));
                    }
                    break;

                // Just the left/P1 keyboard shown
                case CTR_KEYBOARD0:
                    if (bShowKeyboard  && (keys_pressed & KEY_TOUCH))
                    {
                        keys_touch = 1;
                        ProcessAtariKeypad();
                    }
                    else
                    {
                        ClearAtariKeypad();
                    }
                    if (myCartInfo.special) CheckSpecialKeypadHandling(keys_pressed);
                    break;

                // Both keyboards shown...
                case CTR_KEYBOARD1:
                    if (bShowKeyboard  && (keys_pressed & KEY_TOUCH))
                    {
                        keys_touch = 1;
                        ProcessAtariKeypad();
                    }
                    else
                    {
                        ClearAtariKeypad();
                    }
                    if (myCartInfo.special) CheckSpecialKeypadHandling(keys_pressed);
                    break;
            } // End Controller Switch

            // --------------------------------------------------------------------------------------
            // For things like showing paddles or console switches, we can do this much slower...
            // --------------------------------------------------------------------------------------
            if (dampen==0)
            {
                dampen=10;      // Every 10 frames is good enough...
                if (bShowPaddles || bShowKeyboard || bShowInfo)
                {
                    if (keys_pressed & (KEY_SELECT))
                    {
                        bShowPaddles = false;
                        bShowKeyboard = false;
                        bShowInfo = false;
                        dsShowScreenMain(false);
                    }
                }
                else
                {
                    if (!(keys_pressed & KEY_TOUCH)) myStellaEvent.set(Event::ConsoleSelect,  keys_pressed & (KEY_SELECT));
                }
                if (!(keys_pressed & KEY_TOUCH)) myStellaEvent.set(Event::ConsoleReset, keys_pressed & (KEY_START));

                if (bInitialDiffSet)
                {
                    bInitialDiffSet = false;
                    // Make sure the difficulty switches are correct...
                    if (myCartInfo.left_difficulty)
                    {
                        myStellaEvent.set(Event::ConsoleLeftDifficultyA, 1);
                        myStellaEvent.set(Event::ConsoleLeftDifficultyB, 0);
                    }
                    else
                    {
                        myStellaEvent.set(Event::ConsoleLeftDifficultyA, 0);
                        myStellaEvent.set(Event::ConsoleLeftDifficultyB, 1);
                    }
                    dsDisplayButton(10+myCartInfo.left_difficulty);

                    if (myCartInfo.right_difficulty)
                    {
                        myStellaEvent.set(Event::ConsoleRightDifficultyA, 1);
                        myStellaEvent.set(Event::ConsoleRightDifficultyB, 0);
                    }
                    else
                    {
                        myStellaEvent.set(Event::ConsoleRightDifficultyA, 0);
                        myStellaEvent.set(Event::ConsoleRightDifficultyB, 1);
                    }
                    dsDisplayButton(12+myCartInfo.right_difficulty);

                    dsDisplayButton(3-console_color);
                }

                // -----------------------------------------------------------------------
                // Check the UI keys... this is for offset/scale shift of the display.
                // -----------------------------------------------------------------------
                static u16 ss_dampen = 0;
                if (keys_pressed & (KEY_R | KEY_L))
                {
                    if (myCartInfo.controllerType != CTR_QUADTARI)
                    {
                        if ((keys_pressed & KEY_R) && (keys_pressed & KEY_UP))   myCartInfo.yOffset++;
                        if ((keys_pressed & KEY_R) && (keys_pressed & KEY_DOWN)) myCartInfo.yOffset--;
                        if ((keys_pressed & KEY_R) && (keys_pressed & KEY_LEFT))  myCartInfo.xOffset++;
                        if ((keys_pressed & KEY_R) && (keys_pressed & KEY_RIGHT)) myCartInfo.xOffset--;

                        // Allow vertical scaling from 51% to 100%
                        if ((keys_pressed & KEY_L) && (keys_pressed & KEY_UP))   if (myCartInfo.yScale < 100) myCartInfo.yScale++;
                        if ((keys_pressed & KEY_L) && (keys_pressed & KEY_DOWN)) if (myCartInfo.yScale > 51) myCartInfo.yScale--;

                        // Allow horizontal scaling ... not hugely needed but for some games that don't utilize the entire horizontal width this can be used to zoom in a bit
                        if ((keys_pressed & KEY_L) && (keys_pressed & KEY_LEFT))  if (myCartInfo.xStretch > 0)  myCartInfo.xStretch--;
                        if ((keys_pressed & KEY_L) && (keys_pressed & KEY_RIGHT)) if (myCartInfo.xStretch < 32) myCartInfo.xStretch++;
                    }

                    if ((keys_pressed & (KEY_R | KEY_L | KEY_Y)) == (KEY_R | KEY_L | KEY_Y) && (myCartInfo.controllerType != CTR_BUMPBASH))
                    {
                        if (++ss_dampen == 5)
                        {
                            dsPrintValue(12,0,0, (char*)"SNAPSHOT");
                            (void)screenshot();
                            WAITVBL;WAITVBL;
                            dsPrintValue(12,0,0, (char*)"        ");
                        }
                    }

                    bScreenRefresh = 1;
                } else ss_dampen = 0;


                if (keys_pressed != last_keys_pressed)
                {
                    if ((keys_pressed & KEY_R) && (keys_pressed & KEY_L))
                    {
                        if (keys_pressed & KEY_A)   {lcdSwap();}
                    }
                    last_keys_pressed = keys_pressed;
                }
            }
            else
            {
                dampen--;
            }

        // -------------------------------------------------------------
        // Stuff to do once/second such as FPS display and Debug Data
        // -------------------------------------------------------------
        if (TIMER1_DATA >= 32728)   // 1000MS (1 sec)
        {
            TIMER1_CR = 0;
            TIMER1_DATA = 0;
            TIMER1_CR=TIMER_ENABLE | TIMER_DIV_1024;

#if ATARIVOX_PROFILE
            avoxCpu = AtariVoxProfile::snapshot();
#endif
            if (fpsDisplay)
            {
                dsPrintFPS();
            }
            if (gSaveKeyIsDirty)
            {
                gSaveKeyEEprom->WriteEEtoFile();
            }
            if (gSaveKeyEEWritten == 2)
            {
                dsPrintValue(9,0,0, (char*)"               ");
                gSaveKeyEEWritten = 0;
            }
            else if (gSaveKeyEEWritten == 1)
            {
                dsPrintValue(9,0,0, (char*)"SAVEKEY WRITTEN");
                gSaveKeyEEWritten = 2;
            }
            if (DEBUG_DUMP) DumpDebugData();
        }

        // ----------------------------------------
        // If the information screen is shown...
        // any press of the touch dismisses it...
        // ----------------------------------------
        if (bShowInfo && (info_dampen == 0))
        {
            if (keys_pressed & KEY_TOUCH)
            {
                bShowInfo = false;
                dsShowScreenMain(false);
            }
            keys_touch = 1;
        } else info_dampen--;

        // -----------------------------------------------------------------------------------------
        // If the touch screen was pressed and we are not showing one of the special sub-screens...
        // -----------------------------------------------------------------------------------------
        if ((keys_pressed & KEY_TOUCH) &&  !bShowPaddles && !bShowKeyboard && !bShowInfo)
        {
            if (!keys_touch)
            {
                touchPosition touch;
                keys_touch=1;
                touchRead(&touch);
                iTx = touch.px;
                iTy = touch.py;

                if ((iTx>10) && (iTx<40) && (iTy>26) && (iTy<65))
                { // quit
                    irqDisable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (0) | SOUND_SET_VOLUME);
                    dsDisplayButton(1);
                    if (dsWaitOnQuit()) emuState=STELLADS_QUITSTDS;
                    else
                    {
                        WAITVBL;
                    }
                    if (myCartInfo.soundQuality)
                    {
                        irqEnable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (127) | SOUND_SET_VOLUME);
                    }
                }
                else if ((iTx>240) && (iTx<256) && (iTy>0) && (iTy<20))
                { // Full Speed Toggle ... upper corner...
                    full_speed = 1-full_speed;
                    ShowStatusLine();
                }
                else if ((iTx>0) && (iTx<20) && (iTy>0) && (iTy<20))
                { // FPS Toggle ... upper corner...
                    fpsDisplay = 1-fpsDisplay;
                    if (!fpsDisplay)
                    {
                        dsPrintValue(0,0,0, gAtariVox ? (char *)"                            " : (char *)"          ");
                    }
                    else gAtariFrames=0;
                    ShowStatusLine();
                }
                else if ((iTx>54) && (iTx<85) && (iTy>26) && (iTy<65))
                { // tv type
                    soundPlaySample(clickNoQuit_wav, SoundFormat_16Bit, clickNoQuit_wav_size, 22050, 127, 64, false, 0);
                    console_color=1-console_color;
                    if (console_color)
                    {
                        myStellaEvent.set(Event::ConsoleColor, 1);
                        myStellaEvent.set(Event::ConsoleBlackWhite, 0);
                    }
                    else
                    {
                        myStellaEvent.set(Event::ConsoleColor, 0);
                        myStellaEvent.set(Event::ConsoleBlackWhite, 1);
                    }
                    dampen=5;
                    dsDisplayButton(3-console_color);
                }
                else if ((iTx>100) && (iTx<125) && (iTy>26) && (iTy<65))
                { // Left Difficulty Switch
                    soundPlaySample(clickNoQuit_wav, SoundFormat_16Bit, clickNoQuit_wav_size, 22050, 127, 64, false, 0);
                    myCartInfo.left_difficulty=1-myCartInfo.left_difficulty;
                    if (myCartInfo.left_difficulty)
                    {
                        myStellaEvent.set(Event::ConsoleLeftDifficultyA, 1);
                        myStellaEvent.set(Event::ConsoleLeftDifficultyB, 0);
                    }
                    else
                    {
                        myStellaEvent.set(Event::ConsoleLeftDifficultyA, 0);
                        myStellaEvent.set(Event::ConsoleLeftDifficultyB, 1);
                    }
                    dampen=5;
                    dsDisplayButton(10+myCartInfo.left_difficulty);
                }
                else if ((iTx>135) && (iTx<160) && (iTy>26) && (iTy<65))
                { // Right Difficulty Switch
                    soundPlaySample(clickNoQuit_wav, SoundFormat_16Bit, clickNoQuit_wav_size, 22050, 127, 64, false, 0);
                    myCartInfo.right_difficulty=1-myCartInfo.right_difficulty;
                    if (myCartInfo.right_difficulty)
                    {
                        myStellaEvent.set(Event::ConsoleRightDifficultyA, 1);
                        myStellaEvent.set(Event::ConsoleRightDifficultyB, 0);
                    }
                    else
                    {
                        myStellaEvent.set(Event::ConsoleRightDifficultyA, 0);
                        myStellaEvent.set(Event::ConsoleRightDifficultyB, 1);
                    }
                    dampen=5;
                    dsDisplayButton(12+myCartInfo.right_difficulty);
                }
                else if ((iTx>170) && (iTx<203) && (iTy>26) && (iTy<70))
                { // game select
                    dsDisplayButton(5);
                    bSelectOrResetWasPressed = 1;
                    soundPlaySample(clickNoQuit_wav, SoundFormat_16Bit, clickNoQuit_wav_size, 22050, 127, 64, false, 0);
                    myStellaEvent.set(Event::ConsoleSelect, 1);
                    dampen=10;
                    WAITVBL;
                }
                else if ((iTx>215) && (iTx<253) && (iTy>26) && (iTy<70))
                { // game reset
                    dsDisplayButton(7);
                    bSelectOrResetWasPressed = 1;
                    soundPlaySample(clickNoQuit_wav, SoundFormat_16Bit, clickNoQuit_wav_size, 22050, 127, 64, false, 0);
                    myStellaEvent.set(Event::ConsoleReset, 1);
                    dampen=10;
                    WAITVBL;
                }
                else if ((iTx>47) && (iTx<209) && (iTy>99) && (iTy<133))
                {     // 48,100 -> 208,132 cartridge slot
                    // Find files in current directory and show it
                    irqDisable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (0) | SOUND_SET_VOLUME);
                    vcsFindFiles();
                    romSel=dsWaitForRom();
                    if (romSel)
                    {
                        emuState=STELLADS_PLAYINIT;
                        dsLoadGame(vcsromlist[ucFicAct].filename);
                        dsDisplayButton(3-console_color);
                        dsDisplayButton(10+myCartInfo.left_difficulty);
                        dsDisplayButton(12+myCartInfo.right_difficulty);
                        ShowStatusLine();
                        bInitialDiffSet=true;
                        dampen=0;
                        continue;
                    }
                    else
                    {
                        if (myCartInfo.soundQuality)
                        {
                            irqEnable(IRQ_TIMER2);
                            fifoSendValue32(FIFO_USER_01,(1<<16) | (127) | SOUND_SET_VOLUME);
                        }
                    }
                }
                else if ((iTx>210) && (iTx<250) && (iTy>140) && (iTy<200))  // Configuration
                {
                    irqDisable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (0) | SOUND_SET_VOLUME);
                    ShowConfig();
                    dsShowScreenMain(false);
                    for (int i=0; i<6; i++)
                    {
                        WAITVBL;
                    }
                    if (myCartInfo.soundQuality)
                    {
                        irqEnable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (127) | SOUND_SET_VOLUME);
                    }
                }
                else if ((iTx>5) && (iTx<45) && (iTy>150) && (iTy<200))
                { // Save/Restore State
                    u8 bSaveRestoreAllowed = true;
                    if (gSaveKeyEEprom)
                    {
                        // If the SaveKey / EEPROM is busy in any way, we don't allow Save/Restore State
                        if (gSaveKeyEEprom->IsBusy()) bSaveRestoreAllowed = false;
                    }
                    if (bSaveRestoreAllowed)
                    {
                        irqDisable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (0) | SOUND_SET_VOLUME);
                        dsSaveStateHandler();
                        dsShowScreenMain(false);
                        if (myCartInfo.soundQuality)
                        {
                            irqEnable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (127) | SOUND_SET_VOLUME);
                        }
                    }
                }
                else if ((iTx>=45) && (iTx<90) && (iTy>150) && (iTy<200))
                { // Paddle Mode!
                    if (bShowPaddles == false)
                    {
                        bShowPaddles = true;
                        dsShowScreenPaddles();
                    }
                    else
                    {
                        bShowPaddles = false;
                        dsShowScreenMain(false);
                    }
                }
                else if ((iTx>100) && (iTx<130) && (iTy>150) && (iTy<200))
                { // Keyboard Mode!
                    if (bShowKeyboard == false)
                    {
                        bShowKeyboard = true;
                        dsShowScreenKeypad();
                    }
                    else
                    {
                        bShowKeyboard = false;
                        dsShowScreenMain(false);
                    }
                }
                else if ((iTx>140) && (iTx<160) && (iTy>150) && (iTy<200))
                { // High Score!
                    irqDisable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (0) | SOUND_SET_VOLUME);

                    highscore_display();
                    dsShowScreenMain(false);
                    for (int i=0; i<12; i++)
                    {
                        WAITVBL;
                    }

                    if (myCartInfo.soundQuality)
                    {
                        irqEnable(IRQ_TIMER2); fifoSendValue32(FIFO_USER_01,(1<<16) | (127) | SOUND_SET_VOLUME);
                    }
                }
                else if ((iTx>170) && (iTx<200) && (iTy>150) && (iTy<200))
                { // Instruction Manual!
                    if (bShowInfo == false)
                    {
                        bShowInfo = true;
                        info_dampen = 15;
                        dsShowScreenInstructions();
                    }
                    else
                    {
                        bShowInfo = false;
                        dsShowScreenMain(false);
                    }
                }
            }
        }
        else
        {
            if (bSelectOrResetWasPressed)
            {
                dsDisplayButton(4); dsDisplayButton(6); // Select and Reset back to normal
                bSelectOrResetWasPressed = 0;
            }
            keys_touch=0;
        }

        // -------------------------------------------------------------
        // Now, here, at the bottom of the world - update the frame!
        // -------------------------------------------------------------
        if (!bHaltEmulation) theConsole->update();
        break;
        }
    }
}

//----------------------------------------------------------------------------------
// Find files (a26 / bin) available
int a26Filescmp (const void *c1, const void *c2)
{
  FICA2600 *p1 = (FICA2600 *) c1;
  FICA2600 *p2 = (FICA2600 *) c2;

  if (p1->filename[0] == '.' && p2->filename[0] != '.')
      return -1;
  if (p2->filename[0] == '.' && p1->filename[0] != '.')
      return 1;
  if (p1->directory && !(p2->directory))
      return -1;
  if (p2->directory && !(p1->directory))
      return 1;
  return strcasecmp (p1->filename, p2->filename);
}

static char filenametmp[MAX_FILE_NAME_LEN+1];
void vcsFindFiles(void)
{
  DIR *pdir;
  struct dirent *pent;

  countvcs = 0;

  pdir = opendir(".");

  if (pdir) {

    while (((pent=readdir(pdir))!=NULL))
    {
      if (countvcs >= MAX_ROMS_PER_DIRECTORY)
      {
          break;    // That's it... no more room to display
      }
      if (strlen(pent->d_name) > MAX_FILE_NAME_LEN)
      {
          continue; // Name is too long... skip it
      }
      strncpy(filenametmp,pent->d_name, MAX_FILE_NAME_LEN);
      filenametmp[MAX_FILE_NAME_LEN-1] = 0;
      if (pent->d_type == DT_DIR)
      {
        // Do not include the [sav] directory
        if (strcasecmp(filenametmp, "sav") != 0)
        {
            if (!( (filenametmp[0] == '.') && (strlen(filenametmp) == 1))) {
              vcsromlist[countvcs].directory = true;
              strcpy(vcsromlist[countvcs].filename,filenametmp);
              countvcs++;
            }
        }
      }
      else {
        if (strlen(filenametmp)>4) {
          if ( (strcasecmp(strrchr(filenametmp, '.'), ".a26") == 0) )  {
            vcsromlist[countvcs].directory = false;
            strcpy(vcsromlist[countvcs].filename,filenametmp);
            countvcs++;
          }
          if ( (strcasecmp(strrchr(filenametmp, '.'), ".bin") == 0) )  {
            vcsromlist[countvcs].directory = false;
            strcpy(vcsromlist[countvcs].filename,filenametmp);
            countvcs++;
          }
        }
      }
    }
    closedir(pdir);
  }
  if (countvcs)
  {
    qsort (vcsromlist, countvcs, sizeof (FICA2600), a26Filescmp);
  }
}

void _putchar(char character) {};   // Not used but needed to link printf()

// End of file
