#include <cassert>
#include <cstdio>
#include <cstring>

enum DebugDevice { DebugDevice_NOCASH, DebugDevice_CONSOLE };
enum { STELLADS_PLAYINIT, STELLADS_MENUINIT };
static int emuState;
static DebugDevice debugDevice;
static bool fatReady;
static unsigned bootErrors, configLoads, gameLoads, menuRuns, redirects;

static void consoleDemoInit() { debugDevice = DebugDevice_CONSOLE; }
static void soundEnable() {}
static void lcdMainOnTop() {}
static bool fatInitDefault() { return fatReady; }
static int iprintf(const char* message)
{
  assert(debugDevice == DebugDevice_CONSOLE);
  assert(!std::strcmp(message, "Unable to initialize libfat!\n"));
  ++bootErrors;
  return 0;
}
static void consoleDebugInit(DebugDevice device)
{
  assert(fatReady && device == DebugDevice_NOCASH);
  debugDevice = device;
  ++redirects;
}
static void LoadConfig()
{
  assert(debugDevice == DebugDevice_NOCASH);
  ++configLoads;
}
static void LoadFavorites() {}
static void dsInitTimer() {}
static void dsInstallSoundEmuFIFO() {}
static void intro_logo() { assert(debugDevice == DebugDevice_NOCASH); }
static void highscore_init() {}
static void dsInitScreenMain() {}
static void dsShowScreenMain(bool full) { assert(full); }
static void dsLoadGame(char*)
{
  assert(debugDevice == DebugDevice_NOCASH);
  assert(emuState == STELLADS_PLAYINIT);
  ++gameLoads;
}
static int chdir(const char*) { return -1; }
static void dsMainLoop()
{
  assert(debugDevice == DebugDevice_NOCASH);
  ++menuRuns;
}
static void dsFreeEmu() {}

#define main dsAppMain
#include "main_console.inc"
#undef main

int main()
{
  char app[] = "StellaDS.nds", rom[] = "Juno First.bin";
  char* argv[] = {app, rom, NULL};
  fatReady = false;
  assert(dsAppMain(2, argv) == -1);
  assert(bootErrors == 1 && !redirects && !configLoads && !gameLoads && !menuRuns);

  fatReady = true;
  assert(dsAppMain(1, argv) == 0);
  assert(emuState == STELLADS_MENUINIT && gameLoads == 0 && menuRuns == 1);
  assert(dsAppMain(2, argv) == 0);
  assert(redirects == 2 && configLoads == 2 && gameLoads == 1 && menuRuns == 2);
  puts("Boot console: FAT failure stays visible; runtime stderr stays off UI VRAM OK");
}
